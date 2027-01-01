# 分布式 AI 训练框架

**MAHE** 是本框架的品牌名。

把宿舍、办公室里的闲置电脑，变成一台能训练的 AI 集群。

本框架以单一原生可执行文件交付，用 **C++17 + 汇编**实现。子端不需要 Node.js、Python、
git、编译器或任何包管理器：一个约 1.5 MB 的静态二进制搞定全部功能（控制台、Master、
Worker、局域网扫描、SSH 部署、数据集、检查点、智能助手）。通过**参数服务器（PS）架构**
与**算力加权数据并行**，最低 2 核 CPU + 局域网即可把多台机器组织成训练集群。

> v0.2 起，整个项目已全部重构为 **C++17 + 汇编**：Node.js 控制面、Python 层、Web 终端
> 与桥接进程全部移除。一个二进制，零运行时依赖。

## 核心特性

- **部署消耗压到最低**：每个平台只有一个约 1.5 MB 的静态可执行文件；复制到任意机器执行
  `mahe worker --master <IP>` 即可入网，无需安装任何东西。
- **SSH 推送自身**：Master 直接把自己这个可执行文件通过 SSH 流式推到目标机并后台启动
  Worker（不 clone 源码、不编译、不需要 Node）；跨平台目标回退为下载预编译发行版二进制。
- **原生加速**：x86-64 使用 GAS AVX2 汇编（`reduce_avx2.S`），aarch64 使用 NEON 汇编
  （`reduce_neon.S`），缺失时自动回退标量实现。
- **不挑机器**：任何 2 核 CPU 的电脑都能当 Worker，参与训练。
- **通信量小**：Worker 本地训练 K 步后只回传参数差值 Δ，Master 按样本数加权聚合，
  通信量约为每步同步梯度的 1/K。
- **终端控制台**：启动字幕播放完成后才初始化训练模块；训练、状态、节点管理、局域网
  扫描部署、数据集、助手都在一个终端里完成。
- **自动发现并部署子端**：扫描局域网并识别设备名称/类型/厂商/开放端口，只展示候选设备；
  在控制台点击「开始训练」后会自动检测所有符合要求（开放 SSH 且免密可达）的设备，直接
  推送二进制并启动 Worker，等待它们入网参与训练。同时保留手动选择与手动脚本部署，可用
  `--no-auto-deploy` 关闭。
- **容错与续跑**：心跳看门狗回收掉线节点、分片回池、quorum 聚合；检查点保存为兼容
  NumPy 的 `.npz` 文件。
- **跨平台**：Windows / Linux / macOS，x86-64 与 aarch64。

## 架构

```text
┌──────────────────────────── mahe（单一可执行文件）──────────────────────────┐
│  CLI / 控制台（src/cli.cpp） train · worker · scan · deploy · datasets ·     │
│                              ask · version · help                            │
├──────────────────────────────────────────────────────────────────────────────┤
│  应用层（src/）：master · worker · model（MLP）· data · wire · npz ·         │
│  lan_scan · deployer · auto_deploy · community · agent · http · json · util  │
├──────────────────────────────────────────────────────────────────────────────┤
│  核心层（core/src/）：protocol · transport · discovery · scheduler ·         │
│  kernel（core/asm 中 AVX2 / NEON 汇编）· node（CoreNode Master/Worker）      │
└──────────────────────────────────────────────────────────────────────────────┘
```

- **核心层**（[core/](core/)）：帧协议、TCP/UDP 传输、局域网发现、加权调度、
  AVX2/NEON/标量内核、`CoreNode` 生命周期。
- **应用层**（[src/](src/)）：C++ MLP 训练、确定性数据集、Master/Worker 逻辑、
  局域网扫描、单二进制 SSH 部署、社区目录、智能助手与 CLI。
- **构建系统**（[CMakeLists.txt](CMakeLists.txt)）：CMake + 任意 C++17 编译器。
  汇编内核是 GAS `.S` 文件，由 C++ 编译器直接汇编，不需要 NASM。

## 环境要求

| 用途 | 要求 |
|---|---|
| 运行 CLI / Master / Worker | **无**——只需 `mahe` 可执行文件 |
| 从源码构建 | CMake 3.16+ 与 C++17 编译器（Linux/macOS `g++`/`clang++`，Windows MinGW `g++` 或 MSVC） |
| 汇编加速 | 自带 GAS `.S` 内核（x86-64 AVX2 / aarch64 NEON），不可用时回退标量 |
| 子端自动部署 | Master 具备到目标机的 SSH 免密登录；目标机无需预装任何东西 |

## 快速开始

从源码构建：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# 1. 启动交互式控制台（干净启动：只有 Master，不自动训练）
./build/mahe

# 2. 单机自测：自动拉起 2 个本地 Worker 并开始训练
./build/mahe --test --rounds 20
```

控制台启动顺序：先显示启动字幕（UI 就绪），字幕播放完成后才初始化核心、调度器与
检查点模块。进入菜单后可开始训练、查看状态、扫描并部署子端、管理节点、刷新数据集目录、
使用智能助手。

在菜单选择「开始训练」并确认后，会先自动检测局域网内符合要求的设备（开放 SSH 且
未运行 MAHE），并发推送二进制并启动 Worker，等待它们入网（默认最多 60 秒，
`--join-timeout` 可调）后开始训练；没有合格设备时可在提示下选择继续等待手动加入。

也可以直接使用子命令：

```bash
# 无界面 Master：等待 Worker 入网后直接训练
./build/mahe train --dataset builtin:spiral3 --rounds 20

# Worker 入网（同网段可省略 --master，靠 UDP 自动发现）
./build/mahe worker --master 192.168.1.10 --name worker-a

# 扫描局域网设备（默认只显示候选设备）
./build/mahe scan --subnet 192.168.1.0/24

# 通过 SSH 推送二进制并启动 Worker
./build/mahe deploy --host 192.168.1.20

# 生成手动部署脚本
./build/mahe deploy --script posix > mahe-deploy-worker.sh
./build/mahe deploy --script windows --output mahe-deploy-worker.ps1

# 查看数据集目录 / 智能助手
./build/mahe datasets
./build/mahe ask "什么是等效 epoch？"
```

训练结束后检查点写到 `--ckpt` 指定的路径（默认 `checkpoints/mahe_model.npz`），
格式为 NumPy 可直接读取的 `.npz`（`params.npy` + `round.npy`）。每轮日志包含
`workers`、`eval_loss`、`eval_acc`。

## 命令行参考

```text
mahe [console] [选项]             交互式控制台（默认）
mahe train [选项]                 无界面 Master：直接等待 Worker 并开始训练
mahe worker [选项]                作为子端 Worker 入网
mahe scan [--subnet CIDR] [--all] 扫描局域网设备（默认只显示候选设备）
mahe deploy --host <IP>           通过 SSH 推送二进制并启动 Worker
mahe deploy --script posix|windows [--output 文件]
                                  生成手动部署脚本
mahe datasets [--community URL]   查看内置 / 社区数据集目录
mahe ask "问题"                   智能助手（需 DEEPSEEK_API_KEY）
mahe version / help               版本 / 帮助
```

常用选项：

| 参数 | 默认 | 说明 |
|---|---|---|
| `--role master\|worker\|demo` | 空 | 兼容旧用法（等价于对应子命令 / `--test`） |
| `-t`, `--test` | 关 | 自测：拉起 2 个本地 Worker 并自动开始训练 |
| `--dataset` | `builtin:spiral3` | 数据集 id |
| `--rounds` / `--k-steps` / `--batch` / `--lr` / `--hidden` | 20 / 20 / 64 / 0.5 / 32 | 训练超参 |
| `--min-workers` | 1 | 开始训练前等待的最少 Worker 数 |
| `--wait-timeout` | 300 | 等待 Worker 入网的最长秒数 |
| `--auto-deploy` / `--no-auto-deploy` | 开启（`--test` 除外） | 开始训练前自动检测并部署合格设备 |
| `--join-timeout` | 60 | 自动部署后等待子端入网的秒数 |
| `--ckpt` | `checkpoints/mahe_model.npz` | 模型保存路径 |
| `--token` | `mahe-demo-token` | 集群令牌（真实部署务必替换） |
| `--cluster-name` | `mahe-demo` | 集群名（UDP beacon 展示） |
| `--tcp-port` / `--udp-port` | 47820 / 47821 | Master 端口 |
| `--master` / `--master-port` | 空 / 47820 | Worker 直连 Master；省略则 UDP 自动发现 |
| `--name` | `worker-<pid>` | Worker 名称 |
| `--advertise-host` | 本机局域网 IP | 告知子端的 Master 地址 |
| `--subnet` | 本机 /24 | 扫描网段 |
| `--all` | 关 | 扫描时显示全部在线主机 |
| `--community` | 空 | 社区数据集目录地址（或 `MAHE_COMMUNITY_URL`） |
| `--user` / `--key` | 空 | SSH 部署用户名与私钥 |
| `--no-banner` | 关 | 跳过启动字幕 |

> 端口只使用 TCP 47820（训练/心跳/入网）与 UDP 47821（发现广播）。

## 局域网组网

拓扑：一台 Master + N 台 Worker，同一局域网。

- Master 监听 TCP 47820 与 UDP 47821；防火墙需放行 Master 入站 TCP 47820、
  Master 出站与 Worker 入站 UDP 47821。
- 同网段（能收到 UDP 广播）时 Worker 无需指定地址；跨网段或广播被拦时用
  `--master <IP>` 直连。
- Master 与 Worker 的 `--token` 必须一致；默认 `mahe-demo-token` 仅用于演示。
- Master 默认是干净启动，不会自动训练；在控制台菜单选择「开始训练」，或用
  `mahe train` 直接等待并训练。若节点不够，会等待最多 `--wait-timeout` 秒。

## 子端部署

**全自动**：在控制台选择「开始训练」并确认，或执行 `mahe train`（默认开启
`--auto-deploy`），会先扫描局域网、选出所有开放 SSH 的合格设备（已运行 MAHE 的
设备跳过），并发部署：

- **与 Master 同系统同架构**：直接把 Master 自己的 `mahe` 可执行文件经 SSH 流式写到
  目标机 `~/.mahe/bin/mahe`，再后台启动 `mahe worker`；
- **跨平台目标**：在目标机执行小型引导脚本，用 `curl`/`wget` 下载对应平台的预编译
  发行版二进制（`mahe-<os>-<arch>[.exe]`）并启动。

部署只使用 SSH BatchMode（密钥 / ssh-agent），不猜测密码；失败设备记录日志但不阻断
其余设备。

**手动选择**：在控制台菜单选择「扫描局域网并部署子端」，或执行 `mahe scan`：

1. **扫描**：探测本机私有 /24（可用 `--subnet` 指定 CIDR），并发 ICMP（无 ping 时
   回退 TCP 探测），读取邻居表（ARP）取得 MAC、按 OUI 推断厂商，反向 DNS /
   NetBIOS 取主机名，并探测 SSH/SMB/RDP/WinRM/VNC/打印机/MAHE 端口；
2. **筛选**：默认只显示候选设备（开放远程管理端口的电脑/NAS，或已运行 MAHE 的
   机器）；手机、打印机、路由器等非目标设备默认隐藏，`--all` 可展开；
3. **确认**：列表显示主机名、类型、IP、厂商、MAC、部署通道与说明；输入序号（可多选）
   后逐个确认，或输入 `a` 自动部署列表中的全部合格设备；
4. **手动部署**：列表中选择 `m`，或执行 `mahe deploy --script posix|windows` 生成
   脚本，复制到目标机执行；脚本会下载预编译单文件二进制并后台启动 Worker，目标机
   不需要 git、Node、编译器或 Python。

自动部署依赖 SSH 免密登录（`ssh-copy-id`），脚本不包含密码；`--token` 可自定义。

## 数据集与社区目录

内置数据集由描述符参数在各节点本地确定性生成，不传输数据文件：

| id | 名称 | 类别 | 样本 | 用途 |
|---|---|---|---|---|
| `builtin:spiral3` | 三簇螺旋 | 3 | 6000 | 入门，非线性可分 |
| `builtin:gauss3` | 高斯团（三类） | 3 | 6000 | 最简，验证集群与链路 |
| `builtin:rings4` | 同心环（四类） | 4 | 8000 | 稍难，观察更多轮次 |

配置社区目录（可选）：

```bash
mahe --community https://example.com/mahe
# 或
export MAHE_COMMUNITY_URL=https://example.com/mahe
```

会请求 `<base>/catalog.json`（也接受完整 `.json` 地址），格式为数组或
`{"datasets": [...]}`；条目字段与内置描述符一致。拉取失败静默回退内置目录，
未知生成器条目会被跳过。`http://` 使用内置 socket 客户端，`https://` 在系统存在
`curl` 时通过它访问。

## 智能助手

未配置密钥时不发起任何网络请求。启用方式：

```bash
export DEEPSEEK_API_KEY=sk-...
mahe
# 控制台菜单 [8] 智能助手，或直接：
mahe ask "为什么我的 loss 不下降？"
```

可选 `MAHE_DEEPSEEK_MODEL`（默认 `deepseek-chat`）与 `MAHE_DEEPSEEK_BASE`
（默认 `https://api.deepseek.com`）。

## 构建与测试

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release   # 配置
cmake --build build --parallel                    # 构建 build/mahe 与测试
ctest --test-dir build --output-on-failure        # 运行全部 C++ 单测
cmake -S . -B build -DMAHE_NO_ASM=ON              # 强制标量内核
```

- Release 构建使用 `-Os`、静态运行时链接（MinGW 用 `-static`，Linux 用
  `-static-libstdc++ -static-libgcc`）并剥离符号，产出单一自包含可执行文件
  （`build/mahe` 或 `build/mahe.exe`）。
- 测试：`mahe_core_tests`（内核一致性、协议、调度、握手）与 `mahe_tests`
  （JSON、随机数、数据集、MLP 收敛、wire、NPZ、扫描分类、部署脚本、自动部署筛选、
  CLI、社区目录、端到端训练）。

CI（[.github/workflows/ci.yml](.github/workflows/ci.yml)）在 Linux / Windows / macOS
上构建并运行全部测试，并在 Linux 上额外验证标量回退构建。

## 路线图

- v0.2：C++17 + 汇编全量重构、单一原生二进制、SSH 推送自身部署
- v0.3：检查点恢复训练、更丰富的模型与数据集类型、节点认证增强（TLS）

## 安全提示

- 演示令牌 `mahe-demo-token` 仅用于本地演示，部署前必须替换为随机长字符串。
- Master 的 47820/47821 不要暴露到公网；v0.2 无 TLS，仅在可信局域网使用。
- 自动部署脚本包含集群令牌，分发前请确认接收方可信；不要在其中写入密码。
- 自动部署只对 SSH 免密可达的设备生效（BatchMode），不会尝试口令爆破；可用
  `--no-auto-deploy` 关闭。
- 检查点与日志可能包含训练数据统计信息，分发前请确认内容。

## 许可证

GPL-3.0，详见 [LICENSE](LICENSE)。
