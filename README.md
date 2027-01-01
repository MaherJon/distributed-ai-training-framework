# Distributed AI Training Framework

**MAHE** is the brand name of this distributed AI training framework.

Turn idle computers in a dorm, office, or lab into a small AI training cluster.

The framework is shipped as a single native executable written in **C++17 + assembly**. There is no
Node.js, Python, git, compiler, or package manager on Workers: one small static binary
does everything (console, Master, Worker, LAN scan, SSH deployment, datasets,
checkpoints, assistant). A parameter-server (PS) architecture with compute-weighted
data parallelism spreads training across machines with as few as 2 CPU cores over a LAN.

> Since v0.2 the **entire project is native C++17 + assembly** — the Node.js control
> plane, Python layer, Web UI, and bridge process are all gone. One binary, zero runtime
> dependencies.

## Highlights

- **Minimal deployment footprint**: one ~1.5 MB static executable per platform. Copy it
  to any machine and run `mahe worker --master <IP>` — nothing else to install.
- **Push-self SSH deploy**: the Master streams its own executable over SSH to eligible
  LAN machines and starts them as Workers (no git clone, no build, no Node). Cross-OS
  targets fall back to downloading a prebuilt release binary.
- **Native acceleration**: x86-64 uses GAS AVX2 assembly (`reduce_avx2.S`), aarch64 uses
  NEON assembly (`reduce_neon.S`), with automatic scalar fallback and CPUID dispatch.
- **Runs on anything**: any 2-core CPU machine can join as a Worker.
- **Low communication**: each Worker trains K local steps and returns only the parameter
  delta Δ; the Master aggregates deltas weighted by sample count (≈1/K traffic).
- **Terminal console**: startup subtitles play first; only then does the training module
  initialize. Training, status, node management, LAN scan/deploy, datasets, and the
  assistant live in one terminal.
- **Automatic discovery and deployment**: scan the LAN, show device name/type/vendor/open
  ports, keep only candidate devices. When you start training, MAHE automatically detects
  every eligible device (SSH open and key-authenticated), pushes the binary, starts the
  Worker, and waits for it to join. Manual selection and scripts remain available;
  disable with `--no-auto-deploy`.
- **Fault tolerance**: heartbeat watchdog reaps dead nodes, shards return to the pool,
  quorum aggregation, checkpoints written as NumPy-compatible `.npz` files.
- **Cross-platform**: Windows / Linux / macOS on x86-64 and aarch64.

## Architecture

```text
┌──────────────────────────── mahe (single binary) ───────────────────────────┐
│  CLI / console (src/cli.cpp)   train · worker · scan · deploy · datasets ·   │
│                                ask · version · help                          │
├──────────────────────────────────────────────────────────────────────────────┤
│  App layer (src/): master · worker · model (MLP) · data · wire · npz ·       │
│  lan_scan · deployer · auto_deploy · community · agent · http · json · util  │
├──────────────────────────────────────────────────────────────────────────────┤
│  Core layer (core/src/): protocol · transport · discovery · scheduler ·      │
│  kernel (AVX2 / NEON asm in core/asm) · node (CoreNode Master/Worker)        │
└──────────────────────────────────────────────────────────────────────────────┘
```

- **Core** ([core/](core/)): framing, TCP/UDP transport, LAN discovery, weighted
  scheduling, AVX2/NEON/scalar kernels, `CoreNode` lifecycle.
- **App layer** ([src/](src/)): C++ MLP training, deterministic datasets, Master/Worker
  logic, LAN scanning, single-binary SSH deployment, community catalog, assistant, CLI.
- **Build** ([CMakeLists.txt](CMakeLists.txt)): CMake + any C++17 compiler. Assembly
  kernels are GAS `.S` files assembled by the C++ compiler — NASM is not required.

## Requirements

| Purpose | Requirement |
|---|---|
| Run CLI / Master / Worker | **None** — just the `mahe` executable |
| Build from source | CMake 3.16+ and a C++17 compiler (`g++`/`clang++` on Linux/macOS, MinGW `g++` or MSVC on Windows) |
| Assembly acceleration | Bundled GAS `.S` kernels (x86-64 AVX2 / aarch64 NEON); falls back to scalar |
| Automatic worker deployment | Passwordless SSH from Master; target needs nothing installed |

## Quick start

Build from source:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# 1. Start the interactive console (clean start: Master only, no auto-training)
./build/mahe

# 2. Local self-test: spawn 2 local Workers and start training automatically
./build/mahe --test --rounds 20
```

The console plays startup subtitles first (UI ready), then initializes the core,
scheduler, and checkpoint module. The menu covers training, status, LAN scan/deploy,
manual scripts, node management, dataset refresh, and the assistant.

After you choose "start training" and confirm, MAHE automatically scans the LAN for
eligible devices (SSH open, not already running MAHE), pushes the binary in parallel,
waits for Workers to join (60 s by default, `--join-timeout`), and trains. If no
eligible device is found you can choose to keep waiting for manually started Workers.

Subcommands:

```bash
# Headless Master: wait for Workers and train
./build/mahe train --dataset builtin:spiral3 --rounds 20

# Worker (omit --master on the same subnet to use UDP discovery)
./build/mahe worker --master 192.168.1.10 --name worker-a

# Scan the LAN (candidates only by default)
./build/mahe scan --subnet 192.168.1.0/24

# Push the binary to a device over SSH and start a Worker
./build/mahe deploy --host 192.168.1.20

# Generate a manual deployment script
./build/mahe deploy --script posix > mahe-deploy-worker.sh
./build/mahe deploy --script windows --output mahe-deploy-worker.ps1

# Datasets / assistant
./build/mahe datasets
./build/mahe ask "What is an equivalent epoch?"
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
mahe deploy --host <IP>              push binary over SSH and start a Worker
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
| `--user` / `--key` | — | SSH user and private key |
| `--no-banner` | off | Skip startup subtitles |

> Only TCP 47820 (training/heartbeat/join) and UDP 47821 (discovery beacon) are used.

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
with SSH open (skipping machines already running MAHE), and deploys in parallel:

- **Same OS/arch as the Master**: streams the Master's own `mahe` executable over SSH
  to `~/.mahe/bin/mahe` and starts `mahe worker` in the background.
- **Different OS/arch**: runs a small remote bootstrap that downloads the prebuilt
  release binary for the target platform (`mahe-<os>-<arch>[.exe]`) with `curl`/`wget`.

Deployment uses SSH BatchMode (keys / ssh-agent) only — no password guessing; failed
devices are logged without blocking the rest.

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
4. **Manual**: press `m` in the list, or run `mahe deploy --script posix|windows` and
   copy the script to the target. The script downloads the prebuilt single binary and
   starts the Worker; no git, Node, compiler, or Python is needed on the target.

Automatic deployment requires passwordless SSH (`ssh-copy-id`); scripts never contain
passwords. Use `--token` to customize the cluster token.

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
mahe --community https://example.com/mahe
# or
export MAHE_COMMUNITY_URL=https://example.com/mahe
```

Requests `<base>/catalog.json` (or a full `.json` URL); accepts an array or
`{"datasets": [...]}` with the same descriptor fields. Failures fall back to built-ins
silently; entries with unknown generators are skipped. `http://` uses the built-in
socket client; `https://` uses the system `curl` if available.

## Assistant

No external requests are made without a key. To enable:

```bash
export DEEPSEEK_API_KEY=sk-...
mahe
# console menu [8], or:
mahe ask "Why is my loss not decreasing?"
```

Optional `MAHE_DEEPSEEK_MODEL` (default `deepseek-chat`) and `MAHE_DEEPSEEK_BASE`
(default `https://api.deepseek.com`).

## Build and test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release   # configure
cmake --build build --parallel                    # build build/mahe + tests
ctest --test-dir build --output-on-failure        # run all C++ tests
cmake -S . -B build -DMAHE_NO_ASM=ON              # force scalar kernels
```

- Release builds use `-Os` with static runtime linking (`-static` on MinGW,
  `-static-libstdc++ -static-libgcc` on Linux) and stripping, producing a single
  self-contained executable (`build/mahe` or `build/mahe.exe`).
- Tests: `mahe_core_tests` (kernel parity, protocol, scheduler, handshake) and
  `mahe_tests` (JSON, RNG, datasets, MLP convergence, wire, NPZ, scan classification,
  deploy scripts, auto-deploy selection, CLI, community catalog, end-to-end training).

CI ([.github/workflows/ci.yml](.github/workflows/ci.yml)) builds and runs all tests on
Linux / Windows / macOS, plus a scalar-fallback build on Linux.

## Roadmap

- v0.2: full C++17 + assembly rewrite, single native binary, push-self SSH deployment
- v0.3: checkpoint resume, richer model/dataset types, stronger node authentication (TLS)

## Security notes

- `mahe-demo-token` is for local demos only; replace it with a long random string.
- Never expose ports 47820/47821 to the public internet; v0.2 has no TLS and is meant
  for trusted LANs.
- Deployment scripts embed the cluster token; verify recipients before sharing, and
  never put passwords in them.
- Auto-deploy only uses SSH key / agent authentication (BatchMode) and never tries
  passwords; disable it with `--no-auto-deploy` if you do not want LAN scanning.
- Checkpoints and logs may contain training-data statistics; review before sharing.

## License

GPL-3.0. See [LICENSE](LICENSE).
