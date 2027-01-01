# MAHE — Distributed AI Training Framework

Turn idle computers in a dorm, office, or lab into a small AI training cluster.

**MAHE** is a distributed training framework for ordinary users and developers: no GPU
required, and no Python runtime needed on worker machines. A parameter-server (PS)
architecture with compute-weighted data parallelism spreads training across machines
with as few as 2 CPU cores over a LAN.

> Since v0.1 the control plane and terminal are **Node.js + CLI**: the Python control
> plane, the Web UI, and the pybind11 extension have been removed. The C++17 / assembly
> core is unchanged and is exposed to Node.js through a small bridge executable.

## Highlights

- **Runs on anything**: any 2-core CPU machine can join as a Worker.
- **Native acceleration**: the C++17 core handles TCP transport, UDP discovery,
  scheduling, and SIMD kernels; x86-64 uses NASM AVX2 assembly, aarch64 uses NEON
  assembly, with automatic scalar fallback.
- **Low communication**: each Worker trains K local steps and returns only the parameter
  delta Δ; the Master aggregates deltas weighted by sample count (≈1/K traffic).
- **Terminal console**: Node.js CLI replaces the browser UI. Startup subtitles play
  first; only then does the training module initialize. Training, status, node
  management, LAN scan/deploy, datasets, and the assistant live in one terminal.
- **Zero npm dependencies**: Node.js code uses built-in modules only
  (`node:test`, `node:readline`, `node:child_process`, global `fetch`). No
  `npm install` required.
- **Automatic discovery and deployment**: scan the LAN, show device name/type/vendor/open
  ports, and keep only candidate devices. When you start training from the console,
  MAHE automatically detects every eligible device (SSH open and key-authenticated),
  installs the training backend (clone → `node build.js` → background Worker), and waits
  for them to join the training host. Manual selection and scripts remain available;
  disable with `--no-auto-deploy`.
- **Fault tolerance**: heartbeat watchdog reaps dead nodes, shards return to the pool,
  quorum aggregation, checkpoints written as NumPy-compatible `.npz` files.
- **Cross-platform**: Windows / Linux / macOS on x86-64 and aarch64.

## Architecture

```text
┌──────────────────────────── CLI (terminal) ─────────────────────────────┐
│  mahe console  (subtitles → init → menu → train / deploy / manage)      │
└──────────────────────────────────┬──────────────────────────────────────┘
                                   │ Node.js (no third-party packages)
┌──────────────────────────────────▼──────────────────────────────────────┐
│  control plane node/src/: master / worker / data / model / lan_scan /   │
│  deployer / community / agent / npz / wire / bridge                     │
└──────────────────────────────────┬──────────────────────────────────────┘
                                   │ stdin/stdout line protocol (Base64)
┌──────────────────────────────────▼──────────────────────────────────────┐
│  C++17 core core/: transport / discovery / scheduler / kernel / node    │
│  (TCP 47820, UDP 47821, heartbeats, SIMD kernels; asm in core/asm/)     │
└─────────────────────────────────────────────────────────────────────────┘
```

- **C++ core** ([core/](core/)): framing, TCP/UDP transport, LAN discovery,
  weighted scheduling, AVX2/NEON/scalar kernels.
- **Bridge executable** ([bridge_main.cpp](core/bridge/bridge_main.cpp)): wraps the C++
  core as `node/native/mahe-bridge` and speaks a line-based command/event protocol
  over stdin/stdout. No node-gyp, Python, or native Node addon build needed.
- **Node.js control plane** ([node/](node/)): pure-JS MLP training, datasets,
  Master/Worker logic, LAN scanning, worker deployment, community catalog, assistant,
  and CLI.
- **Build system** ([build.js](build.js)): cross-platform build of the C++ core and
  bridge, C++ unit tests, cluster bundles, and portable installer directories.

## Requirements

| Purpose | Requirement |
|---|---|
| Run CLI / Worker | Node.js 18+ |
| Build the C++ core | Any C++17 compiler: `g++`/`clang++` on Linux, `clang++` on macOS, MSVC or MSYS2 `g++` on Windows |
| x86-64 assembly acceleration (optional) | NASM; falls back to scalar if missing (or `--no-asm`) |
| Automatic worker deployment | Passwordless SSH from Master; target needs `git`, Node.js 18+, C++ compiler |

## Quick start

Or install from npm (package name `mahe`):

```bash
npm install -g mahe
mahe --help
```

The `postinstall` hook makes a best-effort build of the C++ bridge for the current
platform (needs a C++17 compiler; NASM is optional on x86-64). A failed build does not
abort installation — install a compiler and run `node build.js` in the package
directory, or point `MAHE_BRIDGE` at an existing bridge executable.

From source:

```bash
# 1. Build the C++ core and bridge (and run C++ unit tests)
node build.js --test

# 2. Run Node.js tests
node --test

# 3. Start the interactive console (clean start: Master only, no auto-training)
node node/bin/mahe.js

# 4. Local self-test: spawn 2 local Workers and start training automatically
node node/bin/mahe.js --test --rounds 20
```

The console plays startup subtitles first (UI ready), and only then notifies the
training module to initialize the C++ core, scheduler, and checkpoint module. The menu
covers training, status, LAN scan/deploy, manual scripts, node management, dataset
refresh, and the assistant.

After you choose "start training" and confirm, MAHE automatically scans the LAN for
eligible devices (SSH open, not already running MAHE), installs the training backend in
parallel, waits for the Workers to join (60 s by default, `--join-timeout`), and then
trains. If no eligible device is found you can choose to keep waiting for manually
started Workers.

Subcommands are also available:

```bash
# Headless Master: wait for Workers and train
node node/bin/mahe.js train --dataset builtin:spiral3 --rounds 20

# Worker (omit --master on the same subnet to use UDP discovery)
node node/bin/mahe.js worker --master 192.168.1.10 --name worker-a

# Scan the LAN (candidates only by default)
node node/bin/mahe.js scan --subnet 192.168.1.0/24

# Generate a manual deployment script
node node/bin/mahe.js deploy --script posix > mahe-deploy-worker.sh
node node/bin/mahe.js deploy --script windows --output mahe-deploy-worker.ps1

# Datasets / assistant
node node/bin/mahe.js datasets
node node/bin/mahe.js ask "What is an equivalent epoch?"
```

Checkpoints are written to `--ckpt` (default `checkpoints/mahe_model.npz`) as a
NumPy-readable `.npz` (`params.npy` + `round.npy`). Each round logs `workers`,
`eval_loss`, and `eval_acc`.

## CLI reference

```text
mahe [console] [options]             interactive console (default)
mahe train [options]                 headless Master: wait for Workers, then train
mahe worker [options]                join as a Worker
mahe scan [--subnet CIDR] [--all]    scan the LAN (candidates only by default)
mahe deploy --host <IP>              deploy a Worker over SSH (clone + build + start)
mahe deploy --script posix|windows [--output file]
                                     generate a manual deployment script
mahe datasets [--community URL]      list built-in / community datasets
mahe ask "question"                  assistant (requires DEEPSEEK_API_KEY)
mahe version / help                  version / help
```

Common options:

| Option | Default | Description |
|---|---|---|
| `--role master\|worker\|demo` | — | Legacy alias for the subcommands / `--test` |
| `-t`, `--test` | off | Spawn 2 local Workers and auto-start training |
| `--dataset` | `builtin:spiral3` | Dataset id |
| `--rounds` / `--k-steps` / `--batch` / `--lr` / `--hidden` | 20 / 20 / 64 / 0.5 / 32 | Training hyper-parameters |
| `--min-workers` | 1 | Minimum Workers required before training starts |
| `--wait-timeout` | 300 | Seconds to wait for Workers |
| `--auto-deploy` / `--no-auto-deploy` | on (except `--test`) | Auto-detect and deploy eligible devices before training |
| `--join-timeout` | 60 | Seconds to wait for auto-deployed Workers to join |
| `--ckpt` | `checkpoints/mahe_model.npz` | Model output path |
| `--token` | `mahe-demo-token` | Cluster token (replace in real deployments) |
| `--cluster-name` | `mahe-demo` | Cluster name (UDP beacon) |
| `--tcp-port` / `--udp-port` | 47820 / 47821 | Master ports |
| `--master` / `--master-port` | — / 47820 | Direct Master address; omit to use UDP discovery |
| `--name` | `worker-<pid>` | Worker name |
| `--advertise-host` | local LAN IP | Master address announced to Workers |
| `--subnet` | local /24 | Scan range |
| `--all` | off | Show all online hosts during scan |
| `--community` | — | Community dataset catalog base (or `MAHE_COMMUNITY_URL`) |
| `--repo` / `--branch` | repo origin / current branch | Source used for Worker deployment |
| `--user` / `--key` | — | SSH user and private key |
| `--no-banner` | off | Skip startup subtitles |

> Only TCP 47820 (training/heartbeat/join) and UDP 47821 (discovery beacon) are used.
> Port 47830 (Web UI) is gone with the Web UI.

## LAN clustering

Topology: one Master + N Workers on the same LAN.

- The Master listens on TCP 47820 and UDP 47821; allow inbound TCP 47820 on the
  Master and UDP 47821 on Workers.
- Same subnet (UDP broadcast works): Workers need no address. Otherwise use
  `--master <IP>`.
- `--token` must match between Master and Workers; `mahe-demo-token` is for demos only.
- The Master starts clean (no auto-training). Choose "start training" in the console,
  or use `mahe train`. If not enough Workers have joined it waits up to
  `--wait-timeout` seconds.

## Worker deployment

**Fully automatic**: choose "start training" in the console, or run `mahe train`
(`--auto-deploy` is on by default). MAHE scans the LAN, selects every eligible device
with SSH open (skipping machines already running MAHE), installs the training backend
in parallel, starts the Workers, and waits for them to join before training. Deployment
uses SSH BatchMode (keys / ssh-agent) only — no password guessing; failed devices are
logged without blocking the rest.

**Manual selection**: use "scan LAN and deploy workers" in the console, or run
`mahe scan`:

1. **Scan**: probes the local private /24 (or `--subnet CIDR`), ICMP with TCP fallback,
   reads the ARP/neighbor table for MAC + OUI vendor, resolves hostname via reverse DNS
   / NetBIOS, and probes SSH/SMB/RDP/WinRM/VNC/printer/MAHE ports.
2. **Filter**: only candidate devices (computers/NAS with remote management ports, or
   machines already running MAHE) are shown. Phones, printers, and routers are hidden
   unless `--all` is passed.
3. **Confirm**: the table shows hostname, type, IP, vendor, MAC, channel, and notes;
   enter indices (comma-separated) and confirm each device, or press `a` to deploy all
   eligible devices automatically.
4. **Deploy**: for SSH-capable devices, the Master runs a bootstrap script over SSH:
   shallow clone the repo/branch → `node build.js` → start the Worker in the background.
5. **Manual**: press `m` in the list, or run `mahe deploy --script posix|windows` and
   copy the script to the target. Targets need `git`, Node.js 18+, and a C++ compiler.

Automatic deployment requires passwordless SSH (`ssh-copy-id`); scripts never contain
passwords. Use `--repo`, `--branch`, `--token` to customize.

## Datasets and community catalog

Built-in datasets are deterministically regenerated on every node from a descriptor,
so data files are never transferred:

| id | Name | Classes | Samples | Purpose |
|---|---|---|---|---|
| `builtin:spiral3` | Three spirals | 3 | 6000 | Starter, non-linearly separable |
| `builtin:gauss3` | Three Gaussians | 3 | 6000 | Easiest, verifies cluster + pipeline |
| `builtin:rings4` | Four concentric rings | 4 | 8000 | Harder, observe more rounds |

Optional community catalog:

```bash
node node/bin/mahe.js --community https://example.com/mahe
# or
export MAHE_COMMUNITY_URL=https://example.com/mahe
```

Requests `<base>/catalog.json` (or a full `.json` URL); accepts an array or
`{"datasets": [...]}` with the same descriptor fields. Failures fall back to built-ins
silently; entries with unknown generators are skipped.

## Assistant

No external requests are made without a key. To enable:

```bash
export DEEPSEEK_API_KEY=sk-...
node node/bin/mahe.js
# console menu [8], or:
node node/bin/mahe.js ask "Why is my loss not decreasing?"
```

Optional `MAHE_DEEPSEEK_MODEL` (default `deepseek-chat`) and `MAHE_DEEPSEEK_BASE`
(default `https://api.deepseek.com`).

## Build, test, and packaging

```bash
node build.js                 # build C++ core + Node bridge (node/native/mahe-bridge)
node build.js --test          # build and run C++ unit tests
node build.js --bundle        # portable directory build/app/MAHE (with install scripts)
node build.js --build-cluster --systems "linux-x86_64,windows-x86_64,mac-aarch64" --master-index 0
node build.js --no-asm        # force scalar kernels
node build.js --compiler g++  # choose compiler
node build.js --clean         # remove build artifacts
```

- **Portable bundle**: `--bundle` produces `build/app/MAHE/` with the prebuilt bridge,
  sources, `mahe.sh` / `mahe.bat`, and `install.sh` / `install.ps1`. Installers copy the
  app to the user directory and create desktop shortcuts (Windows also adds a Start
  Menu entry and an uninstall registry key). Targets need Node.js 18+ — no Python or npm.
- **Cluster bundle**: `--build-cluster` writes `build/cluster/device_XX_<role>_<os>-<arch>/`.
  Devices matching the build host get a prebuilt bridge; others build on first launch
  via `run_*.sh|bat`.

## Tests

```bash
node build.js --test     # C++ tests (protocol, scheduler, transport, SIMD parity)
node --test              # Node tests (data, model, wire, scan classification, deploy scripts, bridge)
```

CI ([.github/workflows/ci.yml](.github/workflows/ci.yml)) builds and runs C++ tests
and bridge tests on Linux / Windows / macOS, and Node tests on Linux with Node 18 and 22.

## Roadmap

- v0.1: C++ core + Node.js control plane + CLI, LAN scan/deploy, checkpoints, community
  catalog, assistant (implemented)
- v0.2: checkpoint resume, task-level load balancing, data shard pipeline
- v0.3: richer model/dataset types, stronger node authentication (TLS)

## Security notes

- `mahe-demo-token` is for local demos only; replace it with a long random string.
- Never expose ports 47820/47821 to the public internet; v0.1 has no TLS and is meant
  for trusted LANs.
- Deployment scripts embed the cluster token; verify recipients before sharing, and
  never put passwords in them.
- Auto-deploy only uses SSH key / agent authentication (BatchMode) and never tries
  passwords; disable it with `--no-auto-deploy` if you do not want LAN scanning.
- Checkpoints and logs may contain training-data statistics; review before sharing.

## License

GPL-3.0. See [LICENSE](LICENSE).
