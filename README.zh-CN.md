# MAHE — 分布式 AI 训练框架

把宿舍、办公室里的闲置电脑，变成一台能训练的 AI 集群。

**MAHE** 是一个面向普通用户与开发者的分布式 AI 训练框架：不需要 GPU，也不要求
所有机器装好 Python；最低 2 核 CPU + 局域网即可把多台机器组织成一个训练集群，
通过**参数服务器（PS）架构**与**算力加权数据并行**把训练负载分摊到每台机器上。

> v0.1 起，控制面与终端已全部迁移到 **Node.js + 命令行控制台（CLI）**：
> 原 Python 控制面、Web 终端与 pybind11 扩展均已移除；C++17 / 汇编核心保持不变，
> 通过一个轻量桥接进程供 Node.js 调用。

## 核心特性

- **不挑机器**：任何 2 核 CPU 的电脑都能当 Worker，参与训练。
- **原生加速**：C++17 核心负责 TCP 传输、UDP 发现、调度与 SIMD 归约；
  x86-64 使用 NASM 汇编 AVX2，aarch64 使用 NEON 汇编，缺失时自动回退标量实现。
- **通信量小**：Worker 本地训练 K 步后只回传参数差值 Δ，Master 按样本数加权聚合，
  通信量约为每步同步梯度的 1/K。
- **终端控制台**：Node.js CLI 替代浏览器界面——启动字幕播放完成后才初始化训练模块，
  训练、状态、节点管理、局域网扫描部署、数据集、助手都在一个终端里完成。
- **零 npm 依赖**：Node.js 侧只用内置模块（`node:test` / `node:readline` /
  `node:child_process` / 全局 `fetch`），不需要 `npm install`。
- **自动发现并部署子端**：扫描局域网并识别设备名称/类型/厂商/开放端口，只展示候选
  设备；在控制台点击「开始训练」后会自动检测所有符合要求（开放 SSH 且免密可达）的
  设备，直接安装训练后端（拉取源码 → `node build.js` 编译 → 后台启动 Worker）并等待
  它们入网参与训练。同时保留手动选择与手动脚本部署，可用 `--no-auto-deploy` 关闭。
- **容错与续跑**：心跳看门狗回收掉线节点、分片回池、quorum 聚合；检查点保存为
  兼容 NumPy 的 `.npz` 文件。
- **跨平台**：Windows / Linux / macOS，x86-64 与 aarch64。

## 架构

```text
┌─────────────────────────── 终端（CLI）───────────────────────────┐
│  mahe console  (交互式控制台：字幕 → 初始化 → 菜单 → 训练/部署)   │
└───────────────────────────────┬──────────────────────────────────┘
                                │ Node.js（零第三方依赖）
┌───────────────────────────────▼──────────────────────────────────┐
│  控制面 node/src/：master / worker / data / model / lan_scan /   │
│  deployer / community / agent / npz / wire / bridge              │
└───────────────────────────────┬──────────────────────────────────┘
                                │ stdin/stdout 行协议（Base64）
┌───────────────────────────────▼──────────────────────────────────┐
│  C++17 核心 core/：transport / discovery / scheduler / kernel /  │
│  node（TCP 47820、UDP 47821、心跳、SIMD 内核；汇编 core/asm/）    │
└──────────────────────────────────────────────────────────────────┘
```

- **C++ 核心**（[core/](core/)）：帧协议、TCP/UDP 传输、局域网发现、加权调度、
  AVX2/NEON/标量内核。
- **桥接进程**（[bridge_main.cpp](core/bridge/bridge_main.cpp)）：把 C++ 核心包装成
  可执行文件 `node/native/mahe-bridge`，通过逐行命令/事件协议与 Node.js 通信；
  无需 node-gyp、Python 或编译 Node 原生模块。
- **Node.js 控制面**（[node/](node/)）：模型训练（纯 JS MLP）、数据集、Master/Worker
  逻辑、局域网扫描、子端部署、社区目录、智能助手与 CLI。
- **构建系统**（[build.js](build.js)）：跨平台构建 C++ 核心与桥接程序、运行单测、
  生成集群部署包与便携安装目录。

## 环境要求

| 用途 | 要求 |
|---|---|
| 运行 CLI / Worker | Node.js 18+ |
| 构建 C++ 核心 | 任意 C++17 编译器：Linux `g++`/`clang++`、macOS `clang++`、Windows MSVC 或 MSYS2 `g++` |
| x86-64 汇编加速（可选） | NASM；缺失时自动回退标量内核（可用 `--no-asm` 显式关闭） |
| 子端自动部署 | Master 具备到目标机的 SSH 免密登录；目标机有 `git`、Node.js 18+、C++ 编译器 |

## 快速开始

也可以直接通过 npm 安装（包名 `mahe`）：

```bash
npm install -g mahe
mahe --help
```

安装时会尽力自动构建当前平台的 C++ 桥接程序（`postinstall`）；需要本机有 C++17
编译器（x86-64 可选 NASM）。构建失败不会阻断安装，安装编译器后在包目录执行
`node build.js` 即可，也可用 `MAHE_BRIDGE` 指向已有桥接程序。

从源码运行：

```bash
# 1. 构建 C++ 核心与桥接程序（并运行 C++ 单测）
node build.js --test

# 2. 运行 Node.js 测试
node --test

# 3. 启动交互式控制台（干净启动：只有 Master，不自动训练）
node node/bin/mahe.js

# 4. 单机自测：自动拉起 2 个本地 Worker 并开始训练
node node/bin/mahe.js --test --rounds 20
```

控制台启动顺序：先显示启动字幕（UI 就绪），字幕播放完成后才通知训练模块初始化
C++ 核心、调度器与检查点模块。进入菜单后可开始训练、查看状态、扫描并部署子端、
管理节点、刷新数据集目录、使用智能助手。

在菜单选择「开始训练」并确认后，会先自动检测局域网内符合要求的设备（开放 SSH 且
未运行 MAHE），并发安装训练后端并启动 Worker，等待它们入网（默认最多 60 秒，
`--join-timeout` 可调）后开始训练；没有合格设备时可在提示下选择继续等待手动加入。

也可以直接使用子命令：

```bash
# 无界面 Master：等待 Worker 入网后直接训练
node node/bin/mahe.js train --dataset builtin:spiral3 --rounds 20

# Worker 入网（同网段可省略 --master，靠 UDP 自动发现）
node node/bin/mahe.js worker --master 192.168.1.10 --name worker-a

# 扫描局域网设备（默认只显示候选设备）
node node/bin/mahe.js scan --subnet 192.168.1.0/24

# 生成手动部署脚本
node node/bin/mahe.js deploy --script posix > mahe-deploy-worker.sh
node node/bin/mahe.js deploy --script windows --output mahe-deploy-worker.ps1

# 查看数据集目录 / 智能助手
node node/bin/mahe.js datasets
node node/bin/mahe.js ask "什么是等效 epoch？"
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
mahe deploy --host <IP>           通过 SSH 部署子端（拉取源码并编译）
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
| `--repo` / `--branch` | 当前仓库 origin / 当前分支 | 子端部署仓库与分支 |
| `--user` / `--key` | 空 | SSH 部署用户名与私钥 |
| `--no-banner` | 关 | 跳过启动字幕 |

> 端口只使用 TCP 47820（训练/心跳/入网）与 UDP 47821（发现广播）；Web 控制台端口
> 47830 已随 WebUI 一起移除。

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
设备跳过），并发安装训练后端并启动 Worker，随后等待入网并开始训练。部署只使用
SSH BatchMode（密钥 / ssh-agent），不猜测密码；失败设备记录日志但不阻断其余设备。

**手动选择**：在控制台菜单选择「扫描局域网并部署子端」，或执行 `mahe scan`：

1. **扫描**：探测本机私有 /24（可用 `--subnet` 指定 CIDR），并发 ICMP（无 ping 时
   回退 TCP 探测），读取邻居表（ARP）取得 MAC、按 OUI 推断厂商，反向 DNS /
   NetBIOS 取主机名，并探测 SSH/SMB/RDP/WinRM/VNC/打印机/MAHE 端口；
2. **筛选**：默认只显示候选设备（开放远程管理端口的电脑/NAS，或已运行 MAHE 的
   机器）；手机、打印机、路由器等非目标设备默认隐藏，`--all` 可展开；
3. **确认**：列表显示主机名、类型、IP、厂商、MAC、部署通道与说明；输入序号（可多选）
   后逐个确认，或输入 `a` 自动部署列表中的全部合格设备；
4. **执行**：对开放 SSH 的设备，Master 通过 SSH 在目标机执行引导脚本：
   浅克隆仓库/分支 → `node build.js` 编译 C++ 核心与桥接程序 → 后台启动 Worker；
5. **手动部署**：列表中选择 `m`，或执行 `mahe deploy --script posix|windows` 生成
   脚本，复制到目标机执行。目标机需要 `git`、Node.js 18+ 与 C++ 编译器。

自动部署依赖 SSH 免密登录（`ssh-copy-id`），脚本不包含密码；`--repo`、`--branch`、
`--token` 可自定义。

## 数据集与社区目录

内置数据集由描述符参数在各节点本地确定性生成，不传输数据文件：

| id | 名称 | 类别 | 样本 | 用途 |
|---|---|---|---|---|
| `builtin:spiral3` | 三簇螺旋 | 3 | 6000 | 入门，非线性可分 |
| `builtin:gauss3` | 高斯团（三类） | 3 | 6000 | 最简，验证集群与链路 |
| `builtin:rings4` | 同心环（四类） | 4 | 8000 | 稍难，观察更多轮次 |

配置社区目录（可选）：

```bash
node node/bin/mahe.js --community https://example.com/mahe
# 或
export MAHE_COMMUNITY_URL=https://example.com/mahe
```

会请求 `<base>/catalog.json`（也接受完整 `.json` 地址），格式为数组或
`{"datasets": [...]}`；条目字段与内置描述符一致。拉取失败静默回退内置目录，
未知生成器条目会被跳过。

## 智能助手

未配置密钥时不发起任何网络请求。启用方式：

```bash
export DEEPSEEK_API_KEY=sk-...
node node/bin/mahe.js
# 控制台菜单 [8] 智能助手，或直接：
node node/bin/mahe.js ask "为什么我的 loss 不下降？"
```

可选 `MAHE_DEEPSEEK_MODEL`（默认 `deepseek-chat`）与 `MAHE_DEEPSEEK_BASE`
（默认 `https://api.deepseek.com`）。

## 构建、测试与打包

```bash
node build.js                 # 构建 C++ 核心 + Node 桥接程序（node/native/mahe-bridge）
node build.js --test          # 构建并运行 C++ 单测
node build.js --bundle        # 生成便携分发目录 build/app/MAHE（含安装脚本）
node build.js --build-cluster --systems "linux-x86_64,windows-x86_64,mac-aarch64" --master-index 0
node build.js --no-asm        # 强制标量内核
node build.js --compiler g++  # 指定编译器
node build.js --clean         # 清理构建产物
```

- **便携分发**：`--bundle` 输出 `build/app/MAHE/`，包含已构建的桥接程序、源码、
  `mahe.sh` / `mahe.bat`、`install.sh` / `install.ps1`。安装脚本会把程序复制到用户目录
  并创建桌面快捷方式（Windows 额外创建开始菜单项与卸载注册表项）。目标机需要
  Node.js 18+，不需要 Python 或 npm。
- **集群打包**：`--build-cluster` 按设备列表生成 `build/cluster/device_XX_<role>_<os>-<arch>/`，
  与打包机同系统的设备预编译桥接程序，其余在目标机首次运行 `run_*.sh|bat` 时自动构建。

## 测试

```bash
node build.js --test     # C++ 单测（协议、调度、传输、SIMD 内核一致性）
node --test              # Node 单测（数据、模型、负载封装、扫描分类、部署脚本、桥接进程）
```

CI（[.github/workflows/ci.yml](.github/workflows/ci.yml)）在 Linux / Windows / macOS
上构建并运行 C++ 单测与桥接测试，并在 Linux 上以 Node 18 / 22 运行 Node 单测。

## 路线图

- v0.1：C++ 核心 + Node.js 控制面 + CLI、局域网扫描部署、检查点保存、社区数据集目录、
  智能助手（已实现）
- v0.2：检查点恢复训练、任务级负载均衡、数据分片流水线
- v0.3：更丰富的模型与数据集类型、节点认证增强（TLS）

## 安全提示

- 演示令牌 `mahe-demo-token` 仅用于本地演示，部署前必须替换为随机长字符串。
- Master 的 47820/47821 不要暴露到公网；v0.1 无 TLS，仅在可信局域网使用。
- 自动部署脚本包含集群令牌，分发前请确认接收方可信；不要在其中写入密码。
- 检查点与日志可能包含训练数据统计信息，分发前请确认内容。

## 许可证

GPL-3.0，详见 [LICENSE](LICENSE)。
