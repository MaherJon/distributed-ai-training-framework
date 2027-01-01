# 分布式 AI 训练框架设计文档

> 品牌名：MAHE

## 1. 定位与目标

MAHE 是一个 CPU-only 的分布式 AI 训练框架：把局域网里多台普通电脑组织成一个参数
服务器（PS）集群，完成小型模型的训练。设计目标：

- **零运行时依赖**：全部功能编译进单一原生可执行文件（C++17 + 汇编），子端不需要
  Node.js / Python / git / 编译器 / 包管理器；
- **部署消耗最低**：SSH 部署直接把 Master 自身的可执行文件推到目标机并后台启动，
  目标机只多出一个二进制文件；
- **通信量小**：本地多步训练 + 参数差值 Δ 回传（通信量约为每步同步梯度的 1/K）；
- **局域网自动发现与部署**：扫描 → 筛选候选设备 → 确认或自动部署 → 入网训练；
- **跨平台**：Windows / Linux / macOS，x86-64 与 aarch64；SIMD 用 GAS 汇编，
  由 C++ 编译器直接汇编，不依赖 NASM。

## 2. 总体架构

```text
┌──────────────────────────── mahe（单一可执行文件）──────────────────────────┐
│  src/cli.cpp   命令行控制台与子命令（console / train / worker / scan /       │
│                deploy / datasets / ask / version / help）                   │
├──────────────────────────────────────────────────────────────────────────────┤
│  src/  master       Master / 参数服务器 / 聚合 / 评估 / 训练循环              │
│        worker       Worker 任务处理与本地训练                                │
│        model        C++ MLP（float32 参数向量，前向/反向/评估）               │
│        data         数据集描述符与确定性生成器                               │
│        wire         任务/梯度负载封装（8B 头 + JSON + blob）                  │
│        npz          .npz 检查点写出（ZIP store + NPY v1）                    │
│        lan_scan     局域网扫描、设备归类、端口/主机探测                       │
│        deployer     单二进制 SSH 推送部署与手动脚本                           │
│        auto_deploy  自动检测合格设备、并发部署                                │
│        http         极简 HTTP 客户端（http 原生 / https 走 curl）            │
│        community    社区数据集目录                                           │
│        agent        DeepSeek 助手接口                                        │
│        json / util / rng / logger                                            │
├──────────────────────────────────────────────────────────────────────────────┤
│  core/src/   protocol · transport · discovery · scheduler · kernel · node    │
│  core/asm/   reduce_avx2.S（x86-64 GAS） / reduce_neon.S（aarch64）           │
└──────────────────────────────────────────────────────────────────────────────┘
```

## 3. 核心层（core/）

- **protocol**：16 字节帧头（魔数 `MAHE`、版本、类型、标志、request_id、负载长度），
  消息类型 `HELLO(0x01)`、`HELLO_ACK(0x02)`、`HEARTBEAT(0x03)`、
  `TASK_ASSIGN(0x10)`、`TASK_PROGRESS(0x11)`、`GRAD_PUSH(0x12)`、
  `PARAM_SYNC(0x13)`、`TASK_ACK(0x14)`、`TASK_FAIL(0x15)`、
  `CHECKPOINT_NOTICE(0x20)`、`BYE(0x7f)`。
- **transport**：TCP 帧收发、连接管理、写队列背压、跨平台套接字封装。
- **discovery**：UDP 47821 广播/组播发现，携带集群名与令牌指纹。
- **scheduler**：节点表、按算力分数加权分片（`weighted_split`）、任务生命周期、
  心跳看门狗。
- **kernel**：`reduce_add_f32`、`sgd_update_f32`。x86-64 用 `core/asm/reduce_avx2.S`
  （GAS Intel 语法，同时支持 SysV 与 Win64 调用约定），aarch64 用
  `core/asm/reduce_neon.S`；运行期 CPUID/XGETBV 检测 AVX2+FMA，否则回退标量实现，
  编译期 `MAHE_NO_ASM=ON` 可强制标量。
- **node**：`CoreNode` 统一管理 Master/Worker 生命周期、HELLO 握手、心跳与回调；
  控制面直接在进程内调用 `CoreNode`，不再有桥接进程或 IPC。

## 4. 应用层（src/）

### 4.1 训练模型与数据

- **模型**：`MLP(d_in → hidden → tanh → hidden → n_classes → softmax)`，参数存于
  单个 `std::vector<float>`，切片为 `W1/b1/W2/b2`；`loss_and_grads` 手写前向/反向，
  `accuracy` 做评估，参数更新调用 `kernel::sgd_update_f32`（AVX2 融合更新）。
- **数据集**：描述符 `{id, name, generator, n_features, n_classes, size, seed, params,
  source, description, recommended}`。所有节点用同一描述符与同一确定性 PRNG
  （mulberry32，与原实现逐位一致）在本地重建数据集，再按任务下发的
  `shard_offset/shard_len` 切片；训练数据不经过网络。
- **负载封装 wire v1**：`[json_len u32le][blob_len u32le][json][blob]`；参数/Δ 用
  float32 小端 blob。

### 4.2 Master 与参数服务器

- `MasterNode` 持有 `ParameterServer`（全局参数向量 + round 计数）、数据集描述符
  与事件回调；回调来自核心线程，训练循环在独立线程（控制台）或主线程（`train`）。
- **每轮流程**：
  1. 取在线节点，`weighted_split(size)` 按算力加权切分数据；
  2. 为每个节点创建并分配任务，下发 `TASK_ASSIGN`（meta + 当前参数 blob）；
  3. 等待 `GRAD_PUSH`：收到后解包 Δ、记录样本数 `n_samples`，并标记任务完成；
  4. 达到 quorum（默认 80%）或全部回报或超时后聚合：
     `params += Σ (n_i/N)·Δ_i`，加权求和与累加通过 `kernel::reduce_add_f32` 完成；
  5. 在数据集前 1000 条上评估 loss / acc，写入轮次事件与日志；
  6. 每 `ckptEvery` 轮与训练结束保存 `.npz` 检查点。
- **等待与停止**：`train` 先等待至少 `min_workers` 个在线节点（默认 300s），
  `stop_flag` 可在任意等待/轮次间中断。
- **节点移出**：`kick` 先发 `BYE`，再从调度器移除；`clear_nodes` 批量执行。
- **检查点**：`npz.cpp` 写出 ZIP(store) + NPY v1，`params.npy`（float32 一维）与
  `round.npy`（int64 标量），NumPy 可直接 `np.load`。

### 4.3 Worker

- 启动时运行 C++ 矩阵乘基准得到相对 `score`，经 `CoreNode` 入网；
- 收到 `TASK_ASSIGN` 后解包参数与元数据，本地重建数据集并切片；
- 本地执行 `k_steps` 步 mini-batch SGD：每步前向/反向得到梯度，调用
  `sgd_update_f32` 更新参数；记录 `before/after` 得到 Δ；
- 回传 `GRAD_PUSH`（Δ + `n_samples` + loss + 用时）与 `TASK_ACK`；
- 收到 `BYE` 后核心停止连接并退出。

## 5. CLI 交互设计

### 5.1 初始化时序

1. 进程启动后先显示启动字幕（TTY 下逐行延迟），期间**不**创建核心与训练模块；
2. 字幕结束打印 `[UI] 控制台初始化完成，通知训练模块开始初始化`；
3. 之后才启动 Master 核心（传输 / 发现 / 调度 / SIMD）、创建 `MasterNode`、
   加载数据集目录与助手状态；
4. 非交互子命令（`train` / `worker` / `scan` 等）不需要 UI 时序，直接执行。

### 5.2 菜单与子命令

- 交互式控制台菜单：开始训练（数据集 → 轮数/步数/batch/lr/保存路径 → 估算 →
  确认 → 自动部署并等待入网）、停止训练、查看状态、扫描并部署子端、生成手动部署
  脚本、节点管理、刷新数据集目录、智能助手、退出。
- 训练在后台线程运行，菜单仍可响应；日志输出在 TTY 下清除并重绘当前提示符。
- 无界面子命令：`train`、`worker`、`scan`、`deploy`、`datasets`、`ask`。
- `--test`：控制台或 `train` 下自动拉起 2 个本地 Worker 子进程并开始训练；非 TTY
  环境下训练完成后自动退出（便于 CI 与脚本）。

### 5.3 训练量估算

`estimate_training(spec, rounds, k_steps, batch, workers)` 给出：

- `steps_total = rounds × k_steps`；
- `samples_per_round = min(size, k_steps × batch × workers)`；
- `epochs = rounds × samples_per_round / size`；
- `verdict`：`<1` 偏少、`1~50` 适中、`50~200` 充足、`>200` 偏大。

## 6. 子端部署（单二进制）

### 6.0 训练前一键自动部署（默认开启）

`auto_deploy.cpp` 在控制台确认「开始训练」后、或 `mahe train` 启动时（`--test`
与 `--no-auto-deploy` 除外）执行：

1. 自动扫描局域网（同 `lan_scan`，只输出汇总与合格设备）；
2. `select_deploy_targets` 选出 `channel == "ssh" && deployable && !mahe` 的设备；
3. `deploy_all` 以并发 3 通过 SSH BatchMode 部署：
   - **同平台**：探测远端 `uname -s/-m` 与本机一致后，把本机 `mahe` 可执行文件经
     SSH stdin 流式写入 `~/.mahe/bin/mahe`（`chmod +x` + 原子 `mv`），随后
     `nohup mahe worker ...` 后台启动并记录 pid；
   - **跨平台**：在远端用 `curl`/`wget` 下载 `mahe-<os>-<arch>[.exe]` 预编译二进制
     后同样启动；
   - 单台失败只记录日志、不阻断其余设备；
4. 轮询在线 Worker 数，等待新部署设备入网（默认最多 `--join-timeout` 60s），再把
   `min_workers` 提升到实际在线数后开始训练；
5. 无合格设备且当前无在线 Worker 时，控制台提示用户选择继续等待或取消。

安全边界：不猜测密码，只使用已有密钥 / ssh-agent 认证；可用 `--user` / `--key`
指定凭据；`--no-auto-deploy` 完全关闭自动扫描部署。

### 6.1 手动选择流程

1. **发现**：按本机 IPv4 推导 /24（或 `--subnet` CIDR），并发 ICMP 探测（64 并发，
   通过系统 `ping`，缺失时回退 TCP 445/22）；读取 ARP/邻居表取 MAC，按 OUI 推断
   厂商；反向 DNS / NetBIOS 取主机名；探测 22/445/139/3389/5985/548/5900/9100/47820。
2. **归类**：`kind_of` 结合厂商、主机名、端口推断 printer / router / nas / apple /
   phone / tv / iot / computer；`deploy_channel` 给出 ssh / winrm / manual / none；
   `candidate` 决定是否默认展示（手机、打印机、路由器等非目标默认隐藏）。
3. **确认**：控制台打印表格（主机名/类型/IP/厂商/MAC/通道/说明），用户输入序号
   （可多选）并逐个确认。
4. **部署**：对 SSH 设备调用 `run_ssh_deploy`（推送自身或下载预编译二进制 + 后台
   启动 Worker），流式输出远端日志；WinRM/无管理端口设备提示改用手动脚本。
5. **手动**：`deploy --script posix|windows` 或控制台选项生成脚本文件（POSIX sh /
   PowerShell），脚本按 `uname`/系统架构下载预编译单文件二进制并后台启动 Worker；
   也可直接复制本机 `mahe` 二进制到目标机运行。

## 7. 安全与容错

- 令牌仅做入网校验；v0.2 无 TLS，仅限可信局域网；默认令牌必须替换。
- 心跳看门狗将超时节点标记离线并触发 `node_dead`；轮次等待超时按已收到的 Δ 聚合。
- 聚合要求 quorum，避免个别慢节点拖住整轮；无任何回报时跳过该轮。
- 扫描仅允许私有网段且限制地址数（≤1024），避免误扫公网。
- 部署脚本不包含密码，仅依赖 SSH 密钥；脚本内含令牌，分发需谨慎。
- 自动部署只对 SSH 免密可达的设备生效（BatchMode），不会尝试口令爆破。
- 未配置 `DEEPSEEK_API_KEY` 时助手不发起任何网络请求。

## 8. 构建与分发

- 构建系统为 CMake（`CMakeLists.txt`），需要 CMake 3.16+ 与 C++17 编译器：
  - GNU / Clang：`-Os -Wall -Wextra`；汇编内核 `core/asm/*.S` 作为 `ASM` 语言由
    编译器直接汇编，定义 `MAHE_HAS_AVX2_ASM` 启用 AVX2 分支；
  - MSVC：`/O1 /utf-8 /EHsc`，不汇编 `.S`（回退标量）；
  - `-DMAHE_NO_ASM=ON` 强制标量内核。
- 链接：MinGW `-static`，Linux `-static-libstdc++ -static-libgcc`，Release 加 `-s`，
  产出单一自包含可执行文件 `build/mahe`（Windows `mahe.exe`），典型体积约 1.5 MB。
- Windows 额外链接 `ws2_32` 与 `iphlpapi`（网卡枚举）。
- 分发：直接把 `mahe` 二进制复制到目标机即可运行（Windows / Linux / macOS，
  x86-64 / aarch64 各自构建）；发布到 GitHub Releases 时按
  `mahe-<os>-<arch>[.exe]` 命名，即可被跨平台自动部署下载。

## 9. 测试

- `core/tests/test_core.cpp` → `mahe_core_tests`：协议编解码、调度器加权、
  传输/节点集成、SIMD 与标量一致性。
- `tests/test_app.cpp` → `mahe_tests`：JSON、RNG 确定性、数据集与估算、MLP 收敛、
  wire 往返、NPZ 结构、扫描纯函数分类、部署脚本、自动部署筛选、CLI 参数与校验、
  社区目录校验，以及进程内 Master + Worker 端到端训练与检查点。
- CI：Linux / Windows / macOS 构建并运行全部测试；Linux 额外验证
  `MAHE_NO_ASM=ON` 标量回退。

## 10. 路线图

- v0.2：C++17 + 汇编全量重构、单一原生二进制、SSH 推送自身部署
- v0.3：检查点恢复、任务级负载均衡、更多模型/数据集类型、TLS 节点认证
