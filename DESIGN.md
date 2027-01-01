# MAHE 设计文档

## 1. 定位与目标

MAHE 是一个 CPU-only 的分布式 AI 训练框架：把局域网里多台普通电脑组织成一个
参数服务器集群，完成小型模型的训练。设计目标：

- 无 GPU、无 Python 运行时依赖，普通用户能部署；
- 控制面统一为 Node.js（零第三方依赖），终端界面为 CLI；
- C++17 / 汇编核心保持不变，负责协议、传输、发现、调度与 SIMD 内核；
- 通信量小（本地多步训练 + 参数差值 Δ 回传）；
- 局域网内自动发现子端，扫描 → 筛选 → 确认 → 部署；
- 跨平台（Windows / Linux / macOS，x86-64 / aarch64）。

## 2. 总体架构

```text
┌──────────────────────────── CLI 终端 ─────────────────────────────┐
│  mahe console（字幕 → 初始化 → 菜单）/ train / worker / scan ...   │
└───────────────────────────────┬───────────────────────────────────┘
                                │ Node.js（仅内置模块）
┌───────────────────────────────▼───────────────────────────────────┐
│ node/src/                                                         │
│   cli.js       命令行控制台与子命令                               │
│   master.js    Master / 参数服务器 / 聚合 / 评估 / 训练循环        │
│   worker.js    Worker 任务处理与本地训练                           │
│   model.js     纯 JS MLP（float32 参数向量）                       │
│   data.js      数据集描述符与确定性生成器                         │
│   wire.js      任务/梯度负载封装（8B 头 + JSON + blob）            │
│   npz.js       纯 Node 的 .npz 检查点写出                          │
│   bridge.js    C++ 桥接进程封装（命令/应答 + 事件）                │
│   lan_scan.js  局域网扫描与设备归类                               │
│   deployer.js  子端部署脚本与 SSH 执行                            │
│   auto_deploy.js 自动检测合格设备、并发安装训练后端               │
│   community.js 社区数据集目录                                     │
│   agent.js     DeepSeek 助手接口                                  │
│   logger.js    日志                                               │
└───────────────────────────────┬───────────────────────────────────┘
                                │ stdin/stdout 行协议（Base64）
┌───────────────────────────────▼───────────────────────────────────┐
│ core/bridge/bridge_main.cpp → node/native/mahe-bridge             │
├───────────────────────────────────────────────────────────────────┤
│ core/src/  transport / discovery / scheduler / kernel / node      │
│ core/asm/  reduce_avx2.asm（NASM） / reduce_neon.S（aarch64）     │
│ core/include/mahe/*.hpp                                           │
└───────────────────────────────────────────────────────────────────┘
```

## 3. C++ 核心

C++ 核心保持原有实现，不感知上层语言：

- **protocol**：16 字节帧头（魔数 `MAHE`、版本、类型、标志、request_id、负载长度），
  消息类型 `HELLO(0x01)`、`HELLO_ACK(0x02)`、`HEARTBEAT(0x03)`、
  `TASK_ASSIGN(0x10)`、`TASK_PROGRESS(0x11)`、`GRAD_PUSH(0x12)`、
  `PARAM_SYNC(0x13)`、`TASK_ACK(0x14)`、`TASK_FAIL(0x15)`、
  `CHECKPOINT_NOTICE(0x20)`、`BYE(0x7f)`。
- **transport**：TCP 帧收发、连接管理、心跳发送与超时检测。
- **discovery**：UDP 47821 广播/组播发现，携带集群名与令牌指纹。
- **scheduler**：节点表、按算力分数加权分片（`weighted_split`）、任务生命周期。
- **kernel**：`reduce_add_f32`、`sgd_update_f32`，按编译期开关选择 AVX2 / NEON /
  标量实现；`active_impl()` 返回实际生效实现。
- **node**：`CoreNode` 统一管理 Master/Worker 生命周期与回调。

### 3.1 桥接进程

`core/bridge/bridge_main.cpp` 是一个独立可执行文件，包含核心源码并暴露行协议：

- 命令：`<id> <CMD> [args...]`；应答：`OK <id> [data]` / `ERR <id> <base64(msg)>`；
- 事件：`EV MSG ...`、`EV JOIN ...`、`EV DEAD ...`（来自 C++ 工作线程，
  输出加锁保证行完整）；
- 字符串与二进制参数用 Base64，空值以 `-` 占位；
- 支持的命令覆盖：生命周期（`START_MASTER` / `START_WORKER` / `STOP` /
  `IS_RUNNING` / `IS_MASTER` / `SELF_ID`）、消息（`SEND` / `BROADCAST` /
  `SEND_MASTER` / `REPORT_PROGRESS`）、调度器（`SCHED_*`）、内核（`REDUCE_ADD` /
  `SGD_UPDATE` / `KERNEL_IMPL`）、`TOKEN_FP`、`PING`、`QUIT`。

选择独立进程而非 N-API 的原因：不依赖 node-gyp / Python / 平台导入库，任何装有
Node.js 与 C++ 编译器的机器都能构建；代价是每次内核调用有一次 IPC 往返，但
MLP 参数向量只有数百个 float，开销可忽略。

## 4. Node.js 控制面

### 4.1 训练模型与数据

- **模型**：`MLP(d_in → hidden → tanh → hidden → n_classes → softmax)`，参数存于
  单个 `Float32Array`，切片为 `W1/b1/W2/b2`；`lossAndGrads` 为手写前向/反向，
  `accuracy` 做评估。梯度用 JS 计算，参数更新调用 C++ `sgd_update_f32` 内核。
- **数据集**：描述符 `{id, name, generator, n_features, n_classes, size, seed, params}`。
  所有节点用同一描述符与同一确定性 PRNG（mulberry32）在本地重建数据集，再按
  任务下发的 `shard_offset/shard_len` 切片；训练数据不经过网络。
- **负载封装 wire v1**：`[json_len u32le][blob_len u32le][json][blob]`；参数/Δ 用
  float32 小端 blob。

### 4.2 Master 与参数服务器

- `MasterNode` 持有 `ParameterServer`（全局参数向量 + round 计数）、数据集描述符
  与事件回调。
- **每轮流程**：
  1. 取在线节点，`weighted_split(size)` 按算力加权切分数据；
  2. 为每个节点创建并分配任务，下发 `TASK_ASSIGN`（meta + 当前参数 blob）；
  3. 等待 `GRAD_PUSH`：收到后解包 Δ、记录样本数 `n_samples`，并标记任务完成；
  4. 达到 quorum（默认 80%）或全部回报或超时后聚合：
     `params += Σ (n_i/N)·Δ_i`，加权求和与累加通过 C++ `reduce_add_f32` 完成；
  5. 在数据集前 1000 条上评估 loss / acc，写入轮次事件与日志；
  6. 每 `ckptEvery` 轮与训练结束保存 `.npz` 检查点。
- **等待与停止**：`train` 先等待至少 `min_workers` 个在线节点（默认 300s），
  每秒轮询期间保持事件循环可用；`stopFlag` 可在任意等待/轮次间中断。
- **节点移出**：`kick` 先发 `BYE`，再从调度器移除；`clearNodes` 批量执行。
- **检查点**：纯 Node 写出 ZIP(store) + NPY v1，`params.npy`（float32 一维）与
  `round.npy`（int64 标量），NumPy 可直接 `np.load`。

### 4.3 Worker

- 启动时运行纯 JS 矩阵乘基准得到相对 `score`，经 `START_WORKER` 入网；
- 收到 `TASK_ASSIGN` 后解包参数与元数据，本地重建数据集并切片；
- 本地执行 `k_steps` 步 mini-batch SGD：每步前向/反向得到梯度，调用
  `sgd_update_f32` 更新参数；记录 `before/after` 得到 Δ；
- 回传 `GRAD_PUSH`（Δ + `n_samples` + loss + 用时）与 `TASK_ACK`；
- 收到 `BYE` 置 `stopFlag` 并退出。

## 5. CLI 交互设计

### 5.1 初始化时序

原 Web 版的约束在 CLI 中沿用：

1. 进程启动后先由 `playBanner()` 显示启动字幕（终端为 TTY 时逐行延迟），
   期间**不**创建桥接进程、不初始化 C++ 核心；
2. 字幕结束打印 `[UI] 控制台初始化完成，通知训练模块开始初始化`；
3. 之后才 `startMasterCore()`（启动桥接、C++ 核心、调度器）、创建 `MasterNode`、
   加载数据集目录与助手状态；
4. 非交互子命令（`train` / `worker` / `scan` 等）不需要 UI 时序，直接执行。

### 5.2 菜单与子命令

- 交互式控制台菜单：开始训练（数据集 → 轮数/步数/batch/lr/保存路径 → 估算 →
  确认）、停止训练、查看状态、扫描并部署子端、生成手动部署脚本、节点管理、
  刷新数据集目录、智能助手、退出。
- 训练在后台 Promise 中运行，菜单仍可响应；日志输出通过 `ConsoleApp.print`
  在 TTY 下清除并重绘当前提示符。
- 无界面子命令：`train`（直接等待并训练）、`worker`、`scan`、`deploy`、
  `datasets`、`ask`。
- `--test`：控制台或 `train` 下自动拉起 2 个本地 Worker 并开始训练；非 TTY
  环境下训练完成后自动退出（便于 CI 与脚本）。

### 5.3 训练量估算

`estimate(spec, rounds, kSteps, batch, workers)` 给出：

- `steps_total = rounds × kSteps`；
- `samples_per_round = min(size, kSteps × batch × workers)`；
- `epochs = rounds × samples_per_round / size`；
- `verdict`：`<1` 偏少、`1~50` 适中、`50~200` 充足、`>200` 偏大。

## 6. 子端部署

### 6.0 训练前一键自动部署（默认开启）

`auto_deploy.js` 在控制台点击「开始训练」确认后、或 `mahe train` 启动时（`--test`
与 `--no-auto-deploy` 除外）执行：

1. 自动扫描局域网（同 `lan_scan`，不逐台打印设备，只输出汇总与合格设备）；
2. `selectDeployTargets` 选出 `channel === 'ssh' && deployable && !mahe` 的设备；
3. `deployAll` 以并发 3 通过 SSH BatchMode 安装训练后端（浅克隆 → `node build.js`
   → 后台启动 Worker），单台失败只记录日志、不阻断其余设备；
4. `waitForAlive` 轮询在线 Worker 数，等待新部署设备入网（默认最多 `--join-timeout`
   60s），再把 `min_workers` 提升到实际在线数后开始训练；
5. 无合格设备且当前无在线 Worker 时，控制台提示用户选择继续等待或取消。

安全边界：不猜测密码，只使用已有密钥 / ssh-agent 认证；可在 SSH 层通过用户与
`--key` 指定凭据；`--no-auto-deploy` 完全关闭自动扫描部署。

### 6.1 手动选择流程

流程严格遵循“先展示设备名称与类型 → 筛选候选 → 用户确认 → 部署”：

1. **发现**：按本机 IPv4 推导 /24（或 `--subnet` CIDR），并发 ICMP 探测（64 并发），
   无响应时回退 TCP 445/22；读取 ARP/邻居表取 MAC，按 OUI 推断厂商；反向 DNS /
   NetBIOS 取主机名；探测 22/445/139/3389/5985/548/5900/9100/47820。
2. **归类**：`kindOf` 结合厂商、主机名、端口推断 printer / router / nas / apple /
   phone / tv / iot / computer；`deployChannel` 给出 ssh / winrm / manual / none；
   `candidate` 决定是否默认展示（手机、打印机、路由器等非目标默认隐藏）。
3. **确认**：控制台打印表格（主机名/类型/IP/厂商/MAC/通道/说明），用户输入序号
   （可多选）并逐个确认。
4. **部署**：对 SSH 设备，生成 POSIX 引导脚本（浅克隆指定仓库/分支 → `node build.js`
   → 后台启动 `mahe.js worker`），通过 `ssh -o BatchMode=yes ... sh -s` 执行并流式
   输出日志；WinRM/无管理端口设备提示改用手动脚本。
5. **手动**：`deploy --script posix|windows` 或控制台选项生成脚本文件，保留给无法
   免密 SSH 的环境。

## 7. 安全与容错

- 令牌仅做入网校验；v0.1 无 TLS，仅限可信局域网；默认令牌必须替换。
- 心跳看门狗将超时节点标记离线并触发 `EV DEAD`；轮次等待超时按已收到的 Δ 聚合。
- 聚合要求 quorum，避免个别慢节点拖住整轮；无任何回报时跳过该轮。
- 扫描仅允许私有网段且限制地址数（≤1024），避免误扫公网。
- 部署脚本不包含密码，仅依赖 SSH 密钥；脚本内含令牌，分发需谨慎。
- 自动部署只对 SSH 免密可达的设备生效（BatchMode），不会尝试口令爆破；可用
  `--no-auto-deploy` 关闭。

## 8. 构建与分发

`build.js`（Node.js）取代原 `build.py`：

- 环境探测（OS/架构/编译器/NASM）；MSVC 用 `/std:c++17 /O2 /EHsc /MD /utf-8`，
  其他用 `-std=c++17 -O2 -Wall -fPIC`；
- 汇编：x86-64 非 macOS 用 NASM（win64/elf64），aarch64 用 C 编译器汇编 `.S`，
  不可用/失败回退标量；
- 产物：`build/obj/*`、`node/native/mahe-bridge(.exe)`、`build/test_core(.exe)`；
- `--build-cluster`：按设备清单生成 `build/cluster/device_XX_<role>_<os>-<arch>/`，
  含 `core/`、`node/`、`build.js`、`package.json`、启动脚本、`build_here.*`、
  `device_info.json`；与主机同目标时预编译桥接程序；
- `--bundle`：生成 `build/app/MAHE/` 便携目录，附 `mahe.sh` / `mahe.bat`、
  `install.sh` / `install.ps1`（复制到用户目录并创建桌面快捷方式）；
- 所有产物均在 `build/` 与 `node/native/` 下，已被 `.gitignore` 忽略。

### 8.1 npm 发布准备

- `package.json`：`name: mahe`、`bin.mahe → node/bin/mahe.js`、`files` 白名单
  （`build.js`、`core/{bridge,include,src,asm}`、`node/{bin,src,scripts}`、文档与
  LICENSE）、`engines.node >= 18`、`publishConfig.registry` 指向官方 npm；
- `postinstall`（`node/scripts/postinstall.js`）：安装后若当前平台无桥接程序则尽力
  执行 `node build.js`，失败仅警告不阻断安装（可用 `MAHE_SKIP_POSTINSTALL=1` 跳过）；
- `prepublishOnly`：发布前执行 `node build.js --test && node --test`；
- 构建产物（`build/`、`node/native/`、`checkpoints/`）不在 `files` 白名单内，不随包发布。

## 9. 测试

- C++ 单测（`core/tests/test_core.cpp`）：协议编解码、调度器加权、传输/节点集成、
  SIMD 与标量一致性；`node build.js --test` 构建并运行。
- Node 测试（`test/*.test.js`，`node --test`）：数据集确定性、MLP 收敛、wire 往返、
  NPZ 结构、扫描纯函数分类、部署脚本、自动检测/并发部署（`auto_deploy`）、CLI 参数
  校验、社区目录校验，以及需要桥接程序的桥接进程测试（未构建时自动跳过）。
- CI：Linux 上 Node 18/22 跑单测；Linux/Windows/macOS 构建并跑 C++ 单测与桥接测试。

## 10. 路线图

- v0.1：C++ 核心 + Node.js 控制面 + CLI、局域网扫描部署、检查点、社区目录、助手
- v0.2：检查点恢复、任务级负载均衡、数据分片流水线
- v0.3：更多模型/数据集类型、TLS 节点认证
