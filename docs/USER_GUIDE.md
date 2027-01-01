# 分布式 AI 训练框架使用指南（MAHE · C++ / 汇编原生单二进制版）

本文面向终端用户与开发者，介绍如何构建、启动、训练与部署 MAHE。
v0.2 起整个项目为 **C++17 + 汇编**实现的单一可执行文件：控制台、Master、Worker、
局域网扫描、SSH 部署、数据集、检查点与助手全部内置，运行时不依赖 Node.js、Python、
git 或编译器。

## 1. 环境要求

| 用途 | 要求 |
|---|---|
| 运行 CLI / Master / Worker | **无**——只需要 `mahe` 可执行文件 |
| 从源码构建 | CMake 3.16+ 与 C++17 编译器（Linux/macOS `g++`/`clang++`，Windows MinGW `g++` 或 MSVC） |
| 汇编加速（可选） | 仓库自带 GAS `.S` 内核（x86-64 AVX2 / aarch64 NEON）；缺失或 `-DMAHE_NO_ASM=ON` 时回退标量 |
| 子端自动部署 | Master 已配置到目标机的 SSH 免密登录；目标机无需预装任何东西 |

## 2. 构建

在仓库根目录执行：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

产物：

- `build/mahe`（Windows 为 `build/mahe.exe`）：唯一的可执行文件；
- `build/mahe_core_tests`、`build/mahe_tests`：单元测试程序；
- 其余中间文件均在 `build/` 下，已被 `.gitignore` 忽略。

Release 构建使用 `-Os`、静态运行时链接并剥离符号，二进制约 1.5 MB。复制这一个文件到
任意同平台机器即可运行，无需安装任何运行时。

## 3. 快速体验

单机自测会拉起 2 个本地 Worker 并自动开始训练：

```bash
./build/mahe --test --rounds 20
```

- 终端会先播放启动字幕，再初始化核心并开始训练；
- 训练结束后检查点写到 `checkpoints/mahe_model.npz`（可用 `--ckpt` 指定）；
- 每轮日志包含 `round`、`workers`、`eval_loss`、`eval_acc`。

无界面训练（脚本/服务器场景）：

```bash
./build/mahe train --test --rounds 20 --dataset builtin:spiral3
```

## 4. 控制台

### 4.1 启动与初始化时序

```bash
./build/mahe
```

1. 进程先播放启动字幕，此时**不会**启动核心或训练模块；
2. 字幕结束打印 `[UI] 控制台初始化完成，通知训练模块开始初始化`；
3. 随后初始化 Master 核心（传输 / 发现 / 调度 / SIMD）、调度器、参数服务器与
   检查点模块；
4. 加载数据集目录与助手状态，显示主菜单。

默认是**干净启动**：只有 Master，不会自动拉起 Worker，也不会自动训练。

### 4.2 主菜单

```text
──────── MAHE 控制台 ────────
状态：ready · 主控 192.168.1.10
[1] 开始训练（自动检测并部署合格设备）  [2] 停止训练  [3] 查看状态
[4] 扫描局域网并部署子端                [5] 生成手动部署脚本
[6] 节点管理        [7] 刷新数据集目录  [8] 智能助手
[9] 退出
```

- **[1] 开始训练**：选择数据集、轮数、每轮步数、批大小、学习率与模型保存位置
  （回车使用推荐/默认值），确认后显示训练量估算；随后自动扫描局域网、选出所有开放
  SSH 的合格设备，并发推送二进制并启动 Worker，等待入网（默认最多 60 秒，
  `--join-timeout` 可调）后开始训练。训练在后台线程运行，菜单仍可操作。无合格设备
  且无在线 Worker 时会询问是否继续等待手动加入。
- **[2] 停止训练**：通知当前训练在下一轮前停止。
- **[3] 查看状态**：显示训练状态、主控地址、计算内核（`avx2`/`neon`/`scalar`）、
  在线节点与最近 5 轮指标。
- **[4] 扫描局域网并部署子端**：扫描设备 → 展示候选设备 → 输入序号确认，或输入
  `a` 自动部署全部合格设备，`m` 生成手动部署脚本。
- **[5] 生成手动部署脚本**：生成 `mahe-deploy-worker.sh` 或 `.ps1` 到当前目录。
- **[6] 节点管理**：移出单个节点或清空全部节点（发 `BYE` 并从调度器移除）。
- **[7] 刷新数据集目录**：重新拉取内置 + 社区目录。
- **[8] 智能助手**：需设置 `DEEPSEEK_API_KEY`，未设置时只提示、不联网。
- **[9] 退出**：停止训练、关闭本地 Worker 与核心线程。

## 5. 训练参数与估算口径

| 参数 | 默认 | 说明 |
|---|---|---|
| `--dataset` | `builtin:spiral3` | 数据集 id |
| `--rounds` | 20 | 通信轮数（参数聚合次数） |
| `--k-steps` | 20 | 每轮每个节点本地训练的 mini-batch 步数 |
| `--batch` | 64 | 本地 batch 大小 |
| `--lr` | 0.5 | 学习率 |
| `--hidden` | 32 | 隐藏层宽度 |
| `--min-workers` | 1 | 开始训练前等待的最少 Worker 数 |
| `--wait-timeout` | 300 | 等待 Worker 入网的最长秒数 |
| `--ckpt` | `checkpoints/mahe_model.npz` | 模型保存路径（无后缀自动补 `.npz`） |

估算口径：

- 总步数 = `rounds × k_steps`；
- 每轮全局样本数 = `min(数据集大小, k_steps × batch × workers)`；
- 等效 epoch = `rounds × 每轮样本数 / 数据集大小`；
- 建议：`<1` 偏少、`1~50` 适中、`50~200` 充足、`>200` 偏大。

内置数据集：

| id | 名称 | 类别 | 样本 | 推荐参数 |
|---|---|---|---|---|
| `builtin:spiral3` | 三簇螺旋 | 3 | 6000 | rounds=20 k_steps=20 batch=64 |
| `builtin:gauss3` | 高斯团（三类） | 3 | 6000 | rounds=10 k_steps=10 batch=64 |
| `builtin:rings4` | 同心环（四类） | 4 | 8000 | rounds=30 k_steps=20 batch=64 |

## 6. 局域网组网

### 6.1 拓扑

一台 Master + N 台 Worker，同一局域网。Master 负责分发任务、聚合参数、评估与保存
检查点；Worker 只做本地训练并回传参数差值 Δ。

### 6.2 网络与端口

- Master 监听 TCP 47820（入网 / 任务 / 梯度 / 心跳）与 UDP 47821（发现广播）；
- Worker 监听 UDP 47821 接收广播，并主动连接 Master 的 TCP 47820；
- 防火墙需放行 Master 入站 TCP 47820、Worker 入站 UDP 47821；
- 跨网段或广播被拦时，Worker 用 `--master <IP>` 直连。

### 6.3 启动 Master 与 Worker

```bash
# Master（交互式控制台，干净启动）
./build/mahe --token my-secret-token

# 或无界面
./build/mahe train --token my-secret-token --rounds 20

# Worker（同网段可省略 --master）
./build/mahe worker --token my-secret-token --name worker-a
./build/mahe worker --master 192.168.1.10 --token my-secret-token --name worker-b
```

- `--token` 在 Master 与 Worker 上必须一致；默认 `mahe-demo-token` 仅用于演示；
- `--advertise-host <IP>` 可指定告知子端的 Master 地址（默认取本机局域网 IP）；
- `--cluster-name` 用于 UDP 广播中的集群标识。

## 7. 子端部署

### 7.1 自动检测与部署（默认）

点击「开始训练」并确认，或运行 `mahe train`（`--auto-deploy` 默认开启，`--test` 除外）：

1. 扫描局域网，选出开放 SSH 且未运行 MAHE 的设备；
2. 并发 3 台，通过 SSH BatchMode 部署：
   - 同系统同架构：直接推送 Master 自己的 `mahe` 可执行文件到
     `~/.mahe/bin/mahe` 并后台启动 Worker；
   - 跨平台：目标机用 `curl`/`wget` 下载预编译二进制 `mahe-<os>-<arch>[.exe]`
     后启动；
3. 等待新部署的 Worker 入网（`--join-timeout`，默认 60 秒），把 `min_workers`
   提升到实际在线数后开始训练。

要求 Master 已配置免密 SSH（`ssh-copy-id`），可用 `--user`、`--key` 指定凭据；
不会尝试密码。关闭自动部署：`--no-auto-deploy`。

### 7.2 手动选择部署

```bash
./build/mahe scan                          # 扫描局域网（只显示候选设备）
./build/mahe scan --subnet 192.168.1.0/24  # 指定网段
./build/mahe scan --all                    # 显示全部在线主机
./build/mahe deploy --host 192.168.1.20    # SSH 推送二进制并启动 Worker
./build/mahe deploy --host 192.168.1.20 --user pi --key ~/.ssh/id_ed25519
```

扫描会输出：主机名/类型、IP、厂商（OUI）、MAC、部署通道（ssh/winrm/manual/none）、
说明。手机、打印机、路由器等非训练目标默认隐藏。

### 7.3 手动脚本（无 SSH 免密环境）

```bash
./build/mahe deploy --script posix > mahe-deploy-worker.sh
./build/mahe deploy --script windows --output mahe-deploy-worker.ps1
```

把脚本复制到目标机执行：脚本会自动下载对应平台的预编译单文件二进制并后台启动
Worker（POSIX 用 `curl`/`wget`，Windows 用 `Invoke-WebRequest`）。也可以直接把本机
`mahe` 二进制复制到目标机后运行 `mahe worker --master <IP>`。

## 8. 检查点与结果

- 训练过程中每 5 轮及训练结束保存检查点（可用 `--ckpt` 指定路径）；
- 文件为 `.npz`（ZIP store + NPY v1），NumPy 可直接读取：

```python
import numpy as np
data = np.load("checkpoints/mahe_model.npz")
params = data["params.npy"]   # float32 一维参数向量
round_no = data["round.npy"]  # int64 标量
```

## 9. 社区数据集与智能助手

- 社区目录：`--community <base>` 或 `MAHE_COMMUNITY_URL`，请求
  `<base>/catalog.json`（数组或 `{"datasets": [...]}`）；未知生成器条目会被跳过，
  拉取失败回退内置目录；
- 助手：设置 `DEEPSEEK_API_KEY` 后在控制台 [8] 或 `mahe ask "问题"` 使用；
  未设置时不发起任何网络请求；可用 `MAHE_DEEPSEEK_MODEL` / `MAHE_DEEPSEEK_BASE`
  覆盖模型与接口地址；`https://` 请求依赖系统 `curl`。

## 10. 故障排查

| 现象 | 排查方向 |
|---|---|
| `训练核心启动失败：TCP 47820 可能被占用` | 换 `--tcp-port`，或关闭占用进程 / 防火墙 |
| Worker 一直入网失败 | 核对 `--token`；同网段确认 UDP 47821 未被拦；改用 `--master <IP>` |
| 自动部署 0 台成功 | 目标机需开放 SSH 且 Master 已配置免密登录；看日志中的 SSH 错误；可改用手动脚本 |
| 跨平台自动部署失败 | 目标机缺少 `curl`/`wget`，或尚未发布对应平台的 `mahe-<os>-<arch>` 二进制；改为复制本机同平台二进制或手动脚本 |
| 扫描找不到设备 | 确认设备与 Master 同网段、未开 AP 隔离；用 `--subnet` 指定网段；`--all` 查看全部 |
| 训练很慢 / 轮次超时 | 减少 `--k-steps` 或 `--batch`；检查慢节点；单机自测用 `--test` |
| 计算内核显示 `scalar` | 构建时未启用汇编（MSVC 或 `-DMAHE_NO_ASM=ON`），不影响正确性 |
| 中文乱码（Windows 旧终端） | 使用 Windows Terminal / PowerShell 7，或 `chcp 65001` |
| 检查点找不到 | 路径相对当前工作目录；`--ckpt` 无后缀会自动补 `.npz` |

## 11. 性能与安全说明

- 计算内核：x86-64 使用 AVX2+FMA 汇编（运行期 CPUID 检测），aarch64 使用 NEON；
  其余情况自动回退标量；
- 通信量：每轮每节点只回传一个参数向量大小的 Δ，轮内无逐 step 同步；
- 无 TLS：仅限可信局域网；`mahe-demo-token` 仅用于演示，真实部署请更换为随机令牌；
- 自动部署只用 SSH 密钥 / agent，不猜密码；脚本包含令牌，分发前确认接收方可信；
- 发布前检查日志、检查点与脚本中是否包含敏感信息。
