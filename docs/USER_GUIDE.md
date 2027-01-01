# MAHE 使用指南（Node.js CLI 版）

本文面向终端用户与开发者，介绍如何构建、启动、训练与部署 MAHE。
v0.1 起 MAHE 使用 **Node.js 控制面 + 命令行控制台（CLI）**，原 Web 控制台、
Python 控制面与 pybind11 扩展均已移除；C++17 / 汇编核心保持不变。

## 1. 环境要求

| 用途 | 要求 |
|---|---|
| 运行 CLI / Worker | Node.js 18+（无需 `npm install`） |
| 构建 C++ 核心与桥接程序 | C++17 编译器：Linux `g++`/`clang++`、macOS `clang++`、Windows MSVC 或 MSYS2 `g++` |
| x86-64 汇编加速（可选） | NASM；缺失时自动回退标量内核，也可用 `--no-asm` 关闭 |
| 子端自动部署 | Master 已配置到目标机的 SSH 免密登录；目标机有 `git`、Node.js 18+、C++ 编译器 |

## 2. 安装与首次运行

### 2.1 npm 安装

```bash
npm install -g mahe
mahe --help
```

安装后 `postinstall` 会尽力构建当前平台的 C++ 桥接程序（需要 C++17 编译器；
x86-64 可选安装 NASM 启用 AVX2）。构建失败不会阻断安装：装好编译器后在包目录执行
`node build.js`，或用环境变量 `MAHE_BRIDGE` 指向已有的 `mahe-bridge` 可执行文件。
设置 `MAHE_SKIP_POSTINSTALL=1` 可跳过安装时构建。

### 2.2 从源码构建

在仓库根目录执行：

```bash
node build.js --test   # 构建 C++ 核心与桥接程序，并运行 C++ 单测
node --test            # 运行 Node.js 单测（可选）
```

构建产物：

- `node/native/mahe-bridge`（Windows 为 `mahe-bridge.exe`）：C++ 核心桥接程序；
- `build/obj/`、`build/test_core`：编译中间文件与单测程序。

若使用 `--bundle` 生成的便携目录，目标机需要 Node.js 18+，桥接程序已随包附带。

## 3. 快速体验

单机自测会拉起 2 个本地 Worker 并自动开始训练：

```bash
node node/bin/mahe.js --test --rounds 20
```

- 终端会先播放启动字幕，再初始化 C++ 核心并开始训练；
- 训练结束后检查点写到 `checkpoints/mahe_model.npz`（可用 `--ckpt` 指定）；
- 每轮日志包含 `round`、`workers`、`eval_loss`、`eval_acc`。

无界面训练（脚本/服务器场景）：

```bash
node node/bin/mahe.js train --test --rounds 20 --dataset builtin:spiral3
```

## 4. 控制台

### 4.1 启动与初始化时序

```bash
node node/bin/mahe.js
```

1. 进程先播放启动字幕（`playBanner`），此时**不会**启动 C++ 核心或训练模块；
2. 字幕结束打印 `[UI] 控制台初始化完成，通知训练模块开始初始化`；
3. 随后初始化 C++ 核心（传输 / 发现 / 调度 / SIMD）、调度器、参数服务器与评估器；
4. 加载数据集目录与助手状态，显示主菜单。

默认是**干净启动**：只有 Master，不会自动拉起 Worker，也不会自动训练。

### 4.2 主菜单

```text
──────── MAHE 控制台 ────────
状态：ready · 主控 192.168.1.10
[1] 开始训练        [2] 停止训练        [3] 查看状态
[4] 扫描局域网并部署子端                [5] 生成手动部署脚本
[6] 节点管理        [7] 刷新数据集目录  [8] 智能助手
[9] 退出
```

- **[1] 开始训练（自动检测并部署合格设备）**：按提示选择数据集、轮数、每轮步数、
  批大小、学习率与模型保存位置（直接回车使用推荐值/默认值），确认后显示训练量估算；
  随后自动扫描局域网、选出所有开放 SSH 的合格设备，并发安装训练后端并启动 Worker，
  等待它们入网（默认最多 60 秒，`--join-timeout` 可调）后开始训练。训练在后台运行，
  菜单仍可操作。无合格设备且无在线 Worker 时会询问是否继续等待手动加入。
- **[2] 停止训练**：通知当前训练在下一个检查点停止。
- **[3] 查看状态**：显示训练状态、主控地址、计算内核（`avx2`/`neon`/`scalar`）、
  在线节点与最近 5 轮指标。
- **[4] 扫描局域网并部署子端**：扫描设备 → 展示候选设备 → 输入序号确认，或输入
  `a` 自动部署全部合格设备 → 部署。
- **[5] 生成手动部署脚本**：生成 `mahe-deploy-worker.sh` 或 `.ps1` 到当前目录。
- **[6] 节点管理**：移出单个节点或清空全部节点（发 `BYE` 并从调度器移除）。
- **[7] 刷新数据集目录**：重新拉取内置 + 社区目录。
- **[8] 智能助手**：需设置 `DEEPSEEK_API_KEY`，未设置时只提示、不联网。
- **[9] 退出**：停止训练、关闭本地 Worker 与桥接进程。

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
- 每轮样本 = `min(数据集大小, k_steps × batch × workers)`；
- 等效 epoch = `rounds × 每轮样本 ÷ 数据集大小`；
- `<1` 偏少（基本学不到）、`1~50` 适中、`50~200` 充足、`>200` 偏大（小数据集易过拟合）。

## 6. 局域网组网

拓扑：一台 Master + N 台 Worker，同一局域网。Master 监听 TCP 47820（训练/心跳/
入网）与 UDP 47821（发现广播）。

### 6.1 启动 Master

```bash
node node/bin/mahe.js                       # 交互式控制台
node node/bin/mahe.js train --min-workers 2 # 无界面：等待 2 个 Worker 后直接训练
```

### 6.2 启动 Worker

同网段（能收到 UDP 广播）时无需指定地址：

```bash
node node/bin/mahe.js worker --name worker-a
```

跨网段或广播被拦截时直连 Master：

```bash
node node/bin/mahe.js worker --master 192.168.1.10 --name worker-a
```

### 6.3 令牌

Master 与 Worker 通过 `--token` 指定，默认 `mahe-demo-token`。真实部署务必替换为
随机长字符串，并保证两端一致；令牌不匹配的连接会被拒绝。

```bash
node node/bin/mahe.js train --token my-secret-token
node node/bin/mahe.js worker --master 192.168.1.10 --token my-secret-token
```

### 6.4 防火墙

| 端口 | 协议 | 用途 | 需要放行 |
|---|---|---|---|
| 47820 | TCP | 训练/心跳/入网 | Master 入站 |
| 47821 | UDP | 发现广播 | Master 出站、Worker 入站 |

Windows 首次运行会弹防火墙提示，请勾选“专用网络”。

## 7. 子端部署

### 7.1 训练前一键自动部署（默认开启）

控制台确认「开始训练」后，或执行 `mahe train` 时（`--test` 与 `--no-auto-deploy`
除外），会自动：

1. 扫描局域网（只输出汇总与合格设备）；
2. 选出所有开放 SSH 且尚未运行 MAHE 的合格设备；
3. 并发 3 台通过 SSH（BatchMode，仅使用密钥 / ssh-agent，不猜测密码）安装训练后端：
   浅克隆仓库/分支 → `node build.js` → 后台启动 Worker；
4. 等待新部署的 Worker 入网（`--join-timeout`，默认 60 秒），再以实际在线数作为
   最少 Worker 数开始训练；单台部署失败只记录日志，不影响其余设备；
5. 没有合格设备且没有在线 Worker 时，控制台询问是否继续等待手动加入的 Worker。

关闭自动部署：`--no-auto-deploy`（或在 `--test` 自测模式下默认关闭）。

### 7.2 手动选择流程

在控制台选择 **[4] 扫描局域网并部署子端**，或执行 `mahe scan`。流程为
“扫描 → 展示设备名称与类型 → 筛选候选 → 用户确认 → 部署”：

1. **扫描**：探测本机私有 /24（或 `--subnet CIDR`），并发 ICMP（无 ping 时回退
   TCP 445/22）；读取邻居表（ARP）取得 MAC，按 OUI 推断厂商；反向 DNS / NetBIOS
   取主机名；探测 22/445/139/3389/5985/548/5900/9100/47820 端口。
2. **展示与筛选**：表格列出序号、主机名/类型、IP、厂商、MAC、部署通道与说明。
   默认只显示候选设备（开放远程管理端口的电脑/NAS，或已运行 MAHE 的机器）；
   手机、打印机、路由器等非目标设备默认隐藏，`--all` 可展开。
3. **确认**：输入序号（可多选，如 `1,3`），对每台设备确认 `[y/N]`；或输入 `a`
   一次确认并部署列表中的全部合格设备。
4. **执行**：对开放 SSH 的设备，Master 通过 SSH 执行引导脚本：
   浅克隆指定仓库/分支 → `node build.js` 编译 C++ 核心与桥接程序 → 后台启动 Worker，
   并实时输出远端日志。
5. **手动部署**：在列表输入 `m` 或执行以下命令生成脚本，复制到目标机执行：

```bash
node node/bin/mahe.js deploy --script posix > mahe-deploy-worker.sh
node node/bin/mahe.js deploy --script windows --output mahe-deploy-worker.ps1
```

自动部署依赖 SSH 免密登录（`ssh-copy-id`），脚本不含密码；可用 `--repo`、
`--branch`、`--token`、`--advertise-host` 自定义。

非交互扫描（只打印表格或 JSON）：

```bash
node node/bin/mahe.js scan --subnet 192.168.1.0/24
node node/bin/mahe.js scan --all --json
```

## 8. 数据集与社区目录

内置数据集由描述符在各节点本地确定性生成，不传输数据文件：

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
未知生成器条目会被跳过。控制台菜单 `[7]` 可立即重试。

## 9. 智能助手

未配置密钥时不发起任何外部请求。启用方式：

```bash
export DEEPSEEK_API_KEY=sk-...
node node/bin/mahe.js
# 控制台菜单 [8] 智能助手
# 或直接提问：
node node/bin/mahe.js ask "等效 epoch 怎么算？"
```

可选 `MAHE_DEEPSEEK_MODEL`（默认 `deepseek-chat`）与 `MAHE_DEEPSEEK_BASE`
（默认 `https://api.deepseek.com`）。

## 10. 构建与打包

```bash
node build.js                 # 构建 C++ 核心 + 桥接程序
node build.js --test          # 构建并运行 C++ 单测
node build.js --bundle        # 生成便携分发目录 build/app/MAHE
node build.js --build-cluster --systems "linux-x86_64,windows-x86_64,mac-aarch64" --master-index 0
node build.js --no-asm        # 强制标量内核
node build.js --no-bridge     # 只编译目标文件（不链接桥接程序）
node build.js --compiler g++  # 指定编译器
node build.js --clean         # 清理构建产物
```

### 10.1 便携分发（`--bundle`）

输出 `build/app/MAHE/`，包含已构建的桥接程序、`core/`、`node/`、`build.js`、
`package.json`、`mahe.sh` / `mahe.bat`、`install.sh` / `install.ps1` 与 `README.txt`。

- Windows：运行 `install.ps1`，复制到 `%LOCALAPPDATA%\Programs\MAHE`，创建桌面与
  开始菜单快捷方式，并写入卸载注册表项（卸载运行安装目录下的 `uninstall.ps1`）。
- Linux/macOS：运行 `sh install.sh`，复制到 `~/.local/share/mahe`（macOS 为
  `~/Applications/MAHE`），创建 `~/.local/bin/mahe` 启动命令与桌面项。
- 目标机需要 Node.js 18+；不需要 Python 或 npm。

### 10.2 集群部署包（`--build-cluster`）

按设备清单生成：

```text
build/cluster/device_00_master_linux-x86_64/
build/cluster/device_01_worker_linux-aarch64/
...
```

每个包含 `core/`、`node/`、`build.js`、`package.json`、`run_<role>.sh|bat`、
`build_here.sh|bat` 与 `device_info.json`。与打包机同目标系统的设备会预编译桥接
程序；其余包内有 `BUILD_ON_TARGET.txt`，首次运行启动脚本时自动在目标机构建。

## 11. 命令行参考

`mahe` 子命令：

```text
mahe [console] [选项]             交互式控制台（默认）
mahe train [选项]                 无界面 Master：直接等待 Worker 并开始训练
mahe worker [选项]                作为子端 Worker 入网
mahe scan [--subnet CIDR] [--all] 扫描局域网设备（默认只显示候选设备）
mahe deploy --host <IP>           通过 SSH 部署子端
mahe deploy --script posix|windows [--output 文件]
                                  生成手动部署脚本
mahe datasets [--community URL]   查看数据集目录
mahe ask "问题"                   智能助手
mahe version / help               版本 / 帮助
```

参数表：

| 参数 | 默认 | 说明 |
|---|---|---|
| `--role` | 空 | `master` / `worker`；`demo` 等同 `--test`（兼容旧用法） |
| `-t`, `--test` | 关 | 自测：拉起 2 个本地 Worker 并自动开始训练 |
| `--master` | 空 | Worker 直连地址；空则 UDP 自动发现 |
| `--master-port` | 47820 | Worker 连接 Master 的端口 |
| `--name` | `worker-<pid>` | 节点名 |
| `--cluster-name` | `mahe-demo` | 集群名（UDP beacon 展示） |
| `--token` | `mahe-demo-token` | 集群令牌，Master/Worker 必须一致 |
| `--tcp-port` | 47820 | Master TCP 端口 |
| `--udp-port` | 47821 | 发现广播端口 |
| `--advertise-host` | 自动 | 告知子端的 Master 地址 |
| `--subnet` | 本机 /24 | 扫描网段（CIDR） |
| `--all` | 关 | 扫描时显示全部在线主机 |
| `--repo` | 当前仓库 origin | 子端部署源码仓库 |
| `--branch` | 当前分支 / `main` | 子端部署分支 |
| `--user` / `--key` | 空 | SSH 部署用户名与私钥路径 |
| `--community` | 空 | 社区数据集目录地址（或 `MAHE_COMMUNITY_URL`） |
| `--dataset` | `builtin:spiral3` | 默认数据集 id |
| `--rounds` | 20 | 通信轮数 |
| `--k-steps` | 20 | 每轮本地训练步数 |
| `--batch` | 64 | 本地 batch 大小 |
| `--lr` | 0.5 | 学习率 |
| `--hidden` | 32 | 隐藏层宽度 |
| `--min-workers` | 1 | 开始训练前等待的最少 Worker 数 |
| `--wait-timeout` | 300 | 等待节点入网的秒数 |
| `--auto-deploy` / `--no-auto-deploy` | 开启（`--test` 除外） | 开始训练前自动检测并部署合格设备 |
| `--join-timeout` | 60 | 自动部署后等待子端入网的秒数 |
| `--ckpt` | `checkpoints/mahe_model.npz` | 模型保存路径 |
| `--no-banner` | 关 | 跳过启动字幕 |
| `--json` | 关 | `scan` / `datasets` 输出 JSON |
| `--no-prompt` | 关 | `scan` 只打印表格，不进入交互选择 |

`build.js` 参数：

| 参数 | 说明 |
|---|---|
| `--test` | 构建并运行 C++ 单测 |
| `--bundle` | 生成当前平台便携目录与安装脚本 |
| `--build-cluster` + `--systems` + `--master-index` | 生成集群部署包 |
| `--no-asm` | 强制标量内核 |
| `--no-bridge`（旧名 `--no-ext`） | 不链接桥接程序 |
| `--compiler` | 指定编译器（如 `g++-13`、`cl`） |
| `--clean` | 清理产物 |

## 12. 调优建议

- **先看训练量**：估算行会给出等效 epoch；`<1` 说明还没开始收敛，`>200` 在小
  数据集上容易过拟合，优先调 `rounds` 与 `k_steps`。
- **通信太慢**：提高每轮步数（本地多算，减少轮次通信），或增大 batch。
- **收敛不稳**：调低学习率，或提高 `--min-workers` 保证每轮参与者数量。
- **节点算力差异大**：MAHE 已按算力分加权分片；若差异仍明显，可让弱机只作
  Worker、强机作 Master，并适当降低总轮数观察曲线。
- **模型更大**：提高 `--hidden`；Node.js 后端为纯 JS CPU 计算，收益取决于单机算力。
- **验证内核**：控制台状态或日志中的 `计算内核` 应为 `avx2` / `neon`；若为
  `scalar`，检查 NASM 或编译器是否可用。

## 13. 故障排查

| 现象 | 原因 | 处理 |
|---|---|---|
| `未找到 C++ 核心桥接程序（mahe-bridge）` | 尚未构建 | 运行 `node build.js` |
| `未找到 C++ 编译器` | 编译器不在 PATH | Linux 装 `build-essential`；Windows 用 VS x64 终端或 MSYS2；或 `--compiler` 指定 |
| `未找到 NASM` | 未安装 NASM | `apt install nasm` / `winget install nasm`；或 `--no-asm` 回退 |
| 内核显示 `scalar` | 无汇编或 `--no-asm` | 安装 NASM 后重新 `node build.js`；Apple Silicon 检查 `core/asm/reduce_neon.S` |
| Windows `'cl' 不是内部或外部命令` | 没在 VS x64 开发终端 | 打开 *x64 Native Tools Command Prompt*，或先运行 `vcvars64.bat` |
| 训练核心启动失败（端口被占用） | TCP 47820 已被占用 | 关闭占用进程，或 `--tcp-port` 换端口（Worker 同步指定 `--master-port`） |
| Worker 一直连不上 Master | 防火墙 / 跨网段广播被拦 | 放行 TCP 47820 + UDP 47821，或 `--master <IP>` |
| Worker 入网失败（token 不匹配） | 两端令牌不一致 | 核对 `--token` |
| `开始训练` 后一直等待节点 | 没有 Worker 入网 | 检查日志“等待 Worker 入网”；核对令牌与端口；最多等 `--wait-timeout` 秒 |
| 训练结束没有轮次 | 无 Worker 或全部超时 | 查看 `[ERROR]`/`[WARN]` 日志；先用 `--test` 自测 |
| 扫描列表里找不到某台机器 | 默认只显示候选设备 | 加 `--all`；确认目标机开放 SSH/RDP/SMB/WinRM 等端口 |
| 扫描只有网关/路由器，没有电脑 | 目标机防火墙关闭了管理端口，或 ICMP 被拦 | 在目标机开放 SSH/WinRM；或用 `--all` 按 MAC/厂商确认；跨网段手填 CIDR |
| 扫描不到局域网设备 | 跨网段、ICMP 被拦、AP 隔离 | 填写正确 `--subnet`；关闭 AP 隔离；改用 `--master` 直连部署 |
| 自动部署失败（SSH） | 目标机未开 SSH / 未配置免密 / 用户名错误 | 目标机安装并启动 SSH；`ssh-copy-id user@host`；或改用手动脚本 |
| 开始训练时没有自动找到设备 | 设备未开放 SSH、未配置免密，或跨网段 | 检查 `--subnet`；配置 SSH 免密；或用 `--all` 查看全部主机后手动脚本部署 |
| 自动部署成功但 Worker 未入网 | 目标机缺少 Node.js/编译器、令牌不一致或防火墙拦截 | 查看 `[DEPLOY]` 远端日志；确认目标机 Node.js 18+ 与 C++ 编译器；核对 `--token`、TCP 47820 |
| `npm install -g mahe` 后运行报未找到桥接程序 | 安装时缺少 C++ 编译器或构建失败 | 安装编译器后在包目录执行 `node build.js`；或用 `MAHE_BRIDGE` 指定已有桥接程序 |
| 手动脚本报 `未找到 node` | 目标机没有 Node.js 18+ | 安装 Node.js 后重试 |
| 移出节点后列表又出现 | 子端是旧版本，不响应 `BYE` | 用当前分支源码重新部署/重启子端 |
| 智能助手提示“待启用” | 未配置 `DEEPSEEK_API_KEY` | 设置后重启进程；未配置时不会发外部请求 |
| 数据集列表为空 | 目录尚未加载或拉取失败 | 初始化完成后重试；菜单 `[7]` 刷新；查看 `[ERROR]` |
| 终端中文乱码 | Windows 控制台代码页不是 UTF-8 | 使用 Windows Terminal，或先执行 `chcp 65001` |

### 排查内核是否真的加速

```bash
node build.js --test
```

测试会逐元素比对 SIMD 与标量结果；在 Apple Silicon 上 `active_impl()` 应为 `neon`，
x86-64 上为 `avx2`。若为 `scalar`，说明汇编未参与编译。

## 14. FAQ

**需要 GPU 吗？** 不需要。当前后端是 CPU 上的纯 JS MLP，参数更新走 C++ SIMD 内核。

**为什么不再需要 Python？** 控制面、训练逻辑与打包全部迁移到 Node.js；C++ 核心
通过独立桥接进程调用，无需 pybind11 / node-gyp。

**为什么不用 WebUI 了？** v0.1 起终端 CLI 取代浏览器界面，减少常驻 HTTP 服务与
前端维护成本；训练、状态、部署与助手都集中在控制台菜单与子命令里。

**能训练自己的数据吗？** 目前支持“生成器描述符”形式的数据集：描述符随任务下发，
各节点本地确定性重建同一份数据。内置三个示例；社区目录可下发更多描述符，但
生成器必须是已注册类型。任意自有数据文件（CSV/NPZ 分发与分片）在路线图中。

**为什么默认一个节点都没有？** 默认干净环境，避免演示节点混进真实集群；本机
自测用 `--test`，真实节点在控制台扫描部署或手动部署。

**不同系统能混组集群吗？** 可以。帧协议与端口一致，各节点用各自平台的桥接程序；
版本与令牌必须一致。

**数据安全吗？** v0.1 无 TLS，令牌只做入网校验。仅在可信局域网使用；跨公网请
自行加隧道（如 WireGuard）。

**为什么不直接每步同步梯度？** 局域网上传参数量级的流量在每步同步时会成为瓶颈；
本地多步 + Δ 把每轮通信压到一次参数量传输。

## 15. 安全提示

- 演示令牌 `mahe-demo-token` 仅用于本地演示，部署前必须替换。
- Master 的 47820/47821 不要暴露到公网。
- 自动部署脚本包含集群令牌，分发前请确认接收方可信。
- 自动部署依赖 SSH 密钥，不要在脚本中写入密码。
- 检查点与日志可能包含训练数据统计信息，分发前请确认内容。
