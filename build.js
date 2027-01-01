#!/usr/bin/env node
'use strict';

// MAHE 跨平台构建系统（Node.js，替代原 build.py）。
// 职责：
//   1. 环境探测（OS / 架构 / C++ 编译器 / NASM）
//   2. 汇编内核构建（x86-64 → NASM；aarch64 → NEON；失败回退标量）
//   3. C++ 核心静态目标 + Node 桥接程序（node/native/mahe-bridge）
//   4. C++ 单元测试构建与运行（--test）
//   5. 集群部署包（--build-cluster）
//   6. 便携分发目录与安装脚本（--bundle）
//
// 用法：
//   node build.js                     # 构建核心 + 桥接程序
//   node build.js --test              # 构建并运行 C++ 单测
//   node build.js --bundle            # 生成当前平台的便携包与安装脚本
//   node build.js --build-cluster --systems "linux-x86_64,windows-x86_64" --master-index 0
//   node build.js --no-asm            # 强制标量内核
//   node build.js --compiler g++      # 指定编译器
//   node build.js --clean             # 清理产物

const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');

const ROOT = __dirname;
const CORE = path.join(ROOT, 'core');
const SRC = path.join(CORE, 'src');
const ASM = path.join(CORE, 'asm');
const BRIDGE = path.join(CORE, 'bridge');
const TESTS = path.join(CORE, 'tests');
const BUILD = path.join(ROOT, 'build');
const NODE_DIR = path.join(ROOT, 'node');
const NATIVE_OUT = path.join(NODE_DIR, 'native');

const CORE_SOURCES = [
  'transport.cpp',
  'discovery.cpp',
  'scheduler.cpp',
  'kernel.cpp',
  'node.cpp',
];

const IS_WIN = process.platform === 'win32';
const IS_MAC = process.platform === 'darwin';
const IS_X86_64 = process.arch === 'x64';
const IS_AARCH64 = process.arch === 'arm64';
const HOST_OS = IS_WIN ? 'windows' : IS_MAC ? 'darwin' : 'linux';
const HOST_ARCH = IS_X86_64 ? 'x86_64' : IS_AARCH64 ? 'aarch64' : process.arch;

function log(msg) {
  process.stdout.write(`[build] ${msg}\n`);
}

function which(cmd) {
  if (!cmd) return null;
  if (path.isAbsolute(cmd)) {
    try {
      return fs.statSync(cmd).isFile() ? cmd : null;
    } catch {
      return null;
    }
  }
  const exts = IS_WIN ? ['', ...(process.env.PATHEXT || '.EXE;.CMD;.BAT').split(';')] : [''];
  const dirs = (process.env.PATH || '').split(path.delimiter);
  for (const dir of dirs) {
    if (!dir) continue;
    for (const ext of exts) {
      const candidate = path.join(dir, cmd + ext);
      try {
        if (fs.statSync(candidate).isFile()) return candidate;
      } catch {
        // 继续查找
      }
    }
  }
  return null;
}

function run(cmd, args, opts = {}) {
  log([cmd, ...args].join(' '));
  const res = spawnSync(cmd, args, { stdio: 'inherit', cwd: ROOT, ...opts });
  if (res.error) throw res.error;
  if (res.status !== 0) {
    throw new Error(`命令失败（退出码 ${res.status}）：${cmd}`);
  }
  return res;
}

function findCompiler(prefer) {
  const candidates = [];
  if (prefer) candidates.push(prefer);
  if (process.env.CXX) candidates.push(process.env.CXX);
  if (IS_WIN) candidates.push('cl', 'g++', 'clang++');
  else if (IS_MAC) candidates.push('clang++', 'g++');
  else candidates.push('g++', 'clang++');
  for (const c of candidates) {
    const found = which(c);
    if (found) return found;
  }
  throw new Error(
    '未找到 C++ 编译器。Linux 可 apt install g++；Windows 请安装 MSVC 或 MSYS2，或用 --compiler 指定。',
  );
}

function isMsvc(cxx) {
  const name = path.basename(cxx).toLowerCase();
  return name === 'cl' || name === 'cl.exe';
}

function cxxFlags(cxx) {
  if (isMsvc(cxx)) return ['/std:c++17', '/O2', '/EHsc', '/MD', '/utf-8'];
  return ['-std=c++17', '-O2', '-Wall', '-fPIC'];
}

function includeFlags(cxx) {
  const dir = path.join(CORE, 'include');
  return isMsvc(cxx) ? [`/I${dir}`] : [`-I${dir}`];
}

function buildAsm(cxx, noAsm, objDir) {
  if (noAsm) {
    log('已通过 --no-asm 禁用汇编内核，使用标量回退');
    return null;
  }
  if (IS_X86_64 && !IS_MAC) {
    const nasm = which('nasm');
    if (!nasm) {
      if (IS_WIN) {
        log('警告：未找到 NASM，回退标量内核（--no-asm 可静默此警告）');
        return null;
      }
      throw new Error('未找到 NASM。Linux: apt install nasm；或用 --no-asm 回退标量内核。');
    }
    const obj = path.join(objDir, IS_WIN ? 'reduce_avx2.obj' : 'reduce_avx2.o');
    const fmt = IS_WIN ? 'win64' : 'elf64';
    const defines = IS_WIN ? ['-DWIN64'] : ['-DELF'];
    run(nasm, ['-f', fmt, ...defines, '-o', obj, path.join(ASM, 'reduce_avx2.asm')]);
    return obj;
  }
  if (IS_AARCH64) {
    // aarch64（Apple Silicon / AArch64 Linux）：NEON 汇编，C 编译器直接汇编 .S
    const obj = path.join(objDir, 'reduce_neon.o');
    run(cxx, ['-c', '-o', obj, path.join(ASM, 'reduce_neon.S')]);
    return obj;
  }
  log('当前架构不支持汇编加速，使用标量回退');
  return null;
}

function asmDefines(cxx, asmObj) {
  if (!asmObj || !IS_X86_64) return [];
  const name = 'MAHE_HAS_AVX2_ASM';
  return [isMsvc(cxx) ? `/D${name}` : `-D${name}`];
}

function buildObjects(cxx, objDir, extra) {
  const objs = [];
  for (const src of CORE_SOURCES) {
    const ext = IS_WIN ? '.obj' : '.o';
    const obj = path.join(objDir, path.basename(src, '.cpp') + ext);
    const args = [...cxxFlags(cxx), ...includeFlags(cxx), ...extra];
    if (isMsvc(cxx)) {
      args.push('/c', path.join(SRC, src), `/Fo${obj}`);
    } else {
      args.push('-c', path.join(SRC, src), '-o', obj);
    }
    run(cxx, args);
    objs.push(obj);
  }
  return objs;
}

function exeLinkFlags() {
  if (IS_WIN) return ['-static-libgcc', '-static-libstdc++', '-static', '-lws2_32'];
  if (IS_MAC) return [];
  return ['-lpthread'];
}

function buildBridge(cxx, objs, asmObj) {
  fs.mkdirSync(NATIVE_OUT, { recursive: true });
  const out = path.join(NATIVE_OUT, IS_WIN ? 'mahe-bridge.exe' : 'mahe-bridge');
  const sources = [path.join(BRIDGE, 'bridge_main.cpp'), ...objs];
  if (asmObj) sources.push(asmObj);
  if (isMsvc(cxx)) {
    run(cxx, [...cxxFlags(cxx), ...includeFlags(cxx), ...sources, `/Fe:${out}`, '/link']);
  } else {
    run(cxx, [
      ...cxxFlags(cxx),
      ...includeFlags(cxx),
      ...sources,
      ...exeLinkFlags(),
      '-o',
      out,
    ]);
  }
  log(`桥接程序输出：${out}`);
  return out;
}

function buildTests(cxx, objs, asmObj) {
  fs.mkdirSync(BUILD, { recursive: true });
  const out = path.join(BUILD, IS_WIN ? 'test_core.exe' : 'test_core');
  const sources = [path.join(TESTS, 'test_core.cpp'), ...objs];
  if (asmObj) sources.push(asmObj);
  if (isMsvc(cxx)) {
    run(cxx, [...cxxFlags(cxx), ...includeFlags(cxx), ...sources, `/Fe:${out}`, '/link']);
  } else {
    run(cxx, [
      ...cxxFlags(cxx),
      ...includeFlags(cxx),
      ...sources,
      ...exeLinkFlags(),
      '-o',
      out,
    ]);
  }
  return out;
}

function cleanEnv() {
  const env = { ...process.env };
  delete env.LD_LIBRARY_PATH;
  return env;
}

function buildCoreAndBridge(cxx, noAsm) {
  fs.mkdirSync(BUILD, { recursive: true });
  const objDir = path.join(BUILD, 'obj');
  fs.mkdirSync(objDir, { recursive: true });
  const asmObj = buildAsm(cxx, noAsm, objDir);
  const objs = buildObjects(cxx, objDir, asmDefines(cxx, asmObj));
  return { objs, asmObj };
}

// =========================================================================
// 集群打包：按设备数量与目标系统，生成 master / worker 部署包
// =========================================================================

function normalizeSystem(spec) {
  const s = spec.trim().toLowerCase();
  if (!s.includes('-')) {
    throw new Error(`无法解析系统规格：${spec}（格式应为 os-arch，如 linux-x86_64）`);
  }
  const idx = s.indexOf('-');
  let osname = s.slice(0, idx);
  let arch = s.slice(idx + 1);
  osname = { macos: 'darwin', mac: 'darwin', osx: 'darwin' }[osname] || osname;
  arch = { arm64: 'aarch64', amd64: 'x86_64', x64: 'x86_64', 'x86-64': 'x86_64' }[arch] || arch;
  if (!['linux', 'darwin', 'windows'].includes(osname)) {
    throw new Error(`不支持的操作系统：${osname}（仅支持 linux/darwin/windows）`);
  }
  if (!['x86_64', 'aarch64'].includes(arch)) {
    throw new Error(`不支持的架构：${arch}（仅支持 x86_64/aarch64）`);
  }
  return [osname, arch];
}

function parseSystems(spec) {
  return spec.split(',').filter((s) => s.trim()).map(normalizeSystem);
}

function targetMatchesHost(osname, arch) {
  return osname === HOST_OS && arch === HOST_ARCH;
}

function copyFiltered(src, dst, skipNames) {
  fs.cpSync(src, dst, {
    recursive: true,
    filter: (source) => {
      const rel = path.relative(src, source);
      if (!rel) return true;
      const parts = rel.split(path.sep);
      return !parts.some((p) => skipNames.has(p) || /\.(o|obj|so|pyd)$/.test(p));
    },
  });
}

function writeClusterLaunchers(bundle, role) {
  const posix = `#!/usr/bin/env sh
set -e
cd "$(dirname "$0")"
if [ ! -f node/native/mahe-bridge ]; then
  echo "[mahe] 未找到预编译桥接程序，正在目标机上构建..."
  sh build_here.sh
fi
exec node node/bin/mahe.js --role ${role} "$@"
`;
  const win = `@echo off
cd /d "%~dp0"
where node >nul 2>nul || (echo Node.js not found in PATH & exit /b 1)
if not exist node\\native\\mahe-bridge.exe (
  echo [mahe] 未找到预编译桥接程序，正在目标机上构建...
  call build_here.bat
  if errorlevel 1 exit /b 1
)
node node\\bin\\mahe.js --role ${role} %*
`;
  fs.writeFileSync(path.join(bundle, `run_${role}.sh`), posix, 'utf8');
  try {
    fs.chmodSync(path.join(bundle, `run_${role}.sh`), 0o755);
  } catch {
    // Windows 上忽略
  }
  fs.writeFileSync(path.join(bundle, `run_${role}.bat`), win, 'utf8');
  fs.writeFileSync(
    path.join(bundle, 'build_here.sh'),
    '#!/usr/bin/env sh\nset -e\ncd "$(dirname "$0")"\nexec node build.js "$@"\n',
    'utf8',
  );
  try {
    fs.chmodSync(path.join(bundle, 'build_here.sh'), 0o755);
  } catch {
    // 忽略
  }
  fs.writeFileSync(
    path.join(bundle, 'build_here.bat'),
    '@echo off\ncd /d "%~dp0"\nnode build.js %*\n',
    'utf8',
  );
}

function buildCluster(systems, masterIndex, noAsm, compiler) {
  if (!(masterIndex >= 0 && masterIndex < systems.length)) {
    throw new Error(`--master-index 越界：${masterIndex}（设备数 ${systems.length}）`);
  }
  const clusterDir = path.join(BUILD, 'cluster');
  fs.rmSync(clusterDir, { recursive: true, force: true });
  fs.mkdirSync(clusterDir, { recursive: true });

  let hostBridge = null;
  if (systems.some(([o, a]) => targetMatchesHost(o, a))) {
    const cxx = findCompiler(compiler);
    log(`主机 ${HOST_OS}-${HOST_ARCH} 与部分目标一致，构建桥接程序...`);
    const { objs, asmObj } = buildCoreAndBridge(cxx, noAsm);
    hostBridge = buildBridge(cxx, objs, asmObj);
  }

  const skipCore = new Set(['build', '__pycache__']);
  const skipNode = new Set(['native', 'node_modules']);

  for (let i = 0; i < systems.length; i++) {
    const [osname, arch] = systems[i];
    const role = i === masterIndex ? 'master' : 'worker';
    const tag = `${osname}-${arch}`;
    const bundle = path.join(clusterDir, `device_${String(i).padStart(2, '0')}_${role}_${tag}`);
    fs.mkdirSync(bundle, { recursive: true });

    copyFiltered(CORE, path.join(bundle, 'core'), skipCore);
    copyFiltered(NODE_DIR, path.join(bundle, 'node'), skipNode);
    fs.copyFileSync(path.join(ROOT, 'build.js'), path.join(bundle, 'build.js'));
    fs.copyFileSync(path.join(ROOT, 'package.json'), path.join(bundle, 'package.json'));
    for (const doc of ['LICENSE', 'README.zh-CN.md']) {
      if (fs.existsSync(path.join(ROOT, doc))) {
        fs.copyFileSync(path.join(ROOT, doc), path.join(bundle, doc));
      }
    }

    let built = false;
    if (hostBridge && targetMatchesHost(osname, arch)) {
      fs.mkdirSync(path.join(bundle, 'node', 'native'), { recursive: true });
      fs.copyFileSync(hostBridge, path.join(bundle, 'node', 'native', path.basename(hostBridge)));
      built = true;
    } else {
      fs.writeFileSync(
        path.join(bundle, 'BUILD_ON_TARGET.txt'),
        `目标 ${osname}-${arch} 与当前主机 ${HOST_OS}-${HOST_ARCH} 不一致，` +
          '未预编译桥接程序。首次运行 run_*.sh / run_*.bat 时会自动在目标机构建；' +
          '也可手动执行 build_here.sh（POSIX）或 build_here.bat（Windows）。\n',
        'utf8',
      );
    }

    writeClusterLaunchers(bundle, role);
    const info = {
      device_index: i,
      role,
      target_os: osname,
      target_arch: arch,
      bridge_built: built,
      run: `run_${role}.sh (POSIX) / run_${role}.bat (Windows)`,
    };
    fs.writeFileSync(
      path.join(bundle, 'device_info.json'),
      JSON.stringify(info, null, 2),
      'utf8',
    );
    log(`打包：${path.relative(ROOT, bundle)}  role=${role}  预编译=${built}`);
  }
  log(`集群打包完成（${systems.length} 台）→ ${clusterDir}`);
}

// =========================================================================
// 便携分发目录 + 安装脚本（--bundle）
// 说明：不再依赖 PyInstaller；目标机需要 Node.js 18+（C++ 桥接程序已随包附带）。
// =========================================================================

function posixInstallScript() {
  return `#!/usr/bin/env sh
set -eu
SRC="$(cd "$(dirname "$0")" && pwd)"
if [ "$(uname -s)" = "Darwin" ]; then
  ROOT="$HOME/Applications/MAHE"
else
  ROOT="$HOME/.local/share/mahe"
fi
rm -rf "$ROOT"
mkdir -p "$(dirname "$ROOT")"
cp -R "$SRC" "$ROOT"
chmod +x "$ROOT/mahe.sh" "$ROOT/node/bin/mahe.js" 2>/dev/null || true
mkdir -p "$HOME/.local/bin"
ln -sf "$ROOT/mahe.sh" "$HOME/.local/bin/mahe"
if [ "$(uname -s)" != "Darwin" ]; then
  APPS="$HOME/.local/share/applications"
  mkdir -p "$APPS"
  cat > "$APPS/mahe.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=MAHE
Comment=MAHE 分布式 AI 训练终端
Exec="$ROOT/mahe.sh"
Path="$ROOT"
Terminal=true
Categories=Development;Education;
EOF
  DESKTOP="$(xdg-user-dir DESKTOP 2>/dev/null || echo "$HOME/Desktop")"
  if [ -d "$DESKTOP" ]; then
    cp "$APPS/mahe.desktop" "$DESKTOP/mahe.desktop"
    chmod +x "$DESKTOP/mahe.desktop" 2>/dev/null || true
  fi
fi
cat > "$ROOT/uninstall.sh" <<EOF
#!/usr/bin/env sh
rm -rf "$ROOT"
rm -f "$HOME/.local/bin/mahe"
rm -f "$HOME/.local/share/applications/mahe.desktop"
rm -f "$HOME/Desktop/mahe.desktop"
EOF
chmod +x "$ROOT/uninstall.sh"
echo "[OK] 已安装到 $ROOT"
echo "[OK] 启动命令：$HOME/.local/bin/mahe（或在桌面点击 MAHE）"
echo "[OK] 卸载：sh $ROOT/uninstall.sh"
`;
}

function windowsInstallScript() {
  return `$ErrorActionPreference = 'Stop'
$Src = Split-Path -Parent $MyInvocation.MyCommand.Path
$Root = Join-Path $env:LOCALAPPDATA 'Programs\\MAHE'
if (Test-Path $Root) { Remove-Item -Recurse -Force $Root }
New-Item -ItemType Directory -Force (Split-Path $Root) | Out-Null
Copy-Item -Recurse -Force $Src $Root

$ws = New-Object -ComObject WScript.Shell
foreach ($dir in @([Environment]::GetFolderPath('Desktop'), [Environment]::GetFolderPath('Programs'))) {
  $lnk = $ws.CreateShortcut((Join-Path $dir 'MAHE.lnk'))
  $lnk.TargetPath = Join-Path $Root 'mahe.bat'
  $lnk.WorkingDirectory = $Root
  $lnk.Description = 'MAHE 分布式 AI 训练终端'
  $lnk.Save()
}

$uninstall = @'
$ErrorActionPreference = 'SilentlyContinue'
Remove-Item -Force (Join-Path ([Environment]::GetFolderPath('Desktop')) 'MAHE.lnk')
Remove-Item -Force (Join-Path ([Environment]::GetFolderPath('Programs')) 'MAHE.lnk')
Remove-Item -Recurse -Force 'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MAHE'
Remove-Item -Recurse -Force "$env:LOCALAPPDATA\\Programs\\MAHE"
'@
Set-Content -Path (Join-Path $Root 'uninstall.ps1') -Value $uninstall -Encoding UTF8

$key = 'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MAHE'
New-Item -Path $key -Force | Out-Null
Set-ItemProperty -Path $key -Name DisplayName -Value 'MAHE'
Set-ItemProperty -Path $key -Name DisplayVersion -Value '0.1.0'
Set-ItemProperty -Path $key -Name Publisher -Value 'MAHE'
Set-ItemProperty -Path $key -Name InstallLocation -Value $Root
Set-ItemProperty -Path $key -Name UninstallString -Value ('powershell -ExecutionPolicy Bypass -File "' + (Join-Path $Root 'uninstall.ps1') + '"')
Write-Host "[OK] 已安装到 $Root"
Write-Host "[OK] 已创建桌面与开始菜单快捷方式"
Write-Host "[OK] 卸载：powershell -ExecutionPolicy Bypass -File (Join-Path $Root 'uninstall.ps1')"
`;
}

function bundleApp(cxx, noAsm) {
  const { objs, asmObj } = buildCoreAndBridge(cxx, noAsm);
  const bridge = buildBridge(cxx, objs, asmObj);

  const appDir = path.join(BUILD, 'app', 'MAHE');
  fs.rmSync(appDir, { recursive: true, force: true });
  fs.mkdirSync(appDir, { recursive: true });

  const skipCore = new Set(['build']);
  const skipNode = new Set(['node_modules']);
  copyFiltered(CORE, path.join(appDir, 'core'), skipCore);
  copyFiltered(NODE_DIR, path.join(appDir, 'node'), skipNode);
  fs.copyFileSync(path.join(ROOT, 'build.js'), path.join(appDir, 'build.js'));
  fs.copyFileSync(path.join(ROOT, 'package.json'), path.join(appDir, 'package.json'));
  for (const doc of ['LICENSE', 'README.zh-CN.md', 'README.md']) {
    if (fs.existsSync(path.join(ROOT, doc))) {
      fs.copyFileSync(path.join(ROOT, doc), path.join(appDir, doc));
    }
  }
  fs.mkdirSync(path.join(appDir, 'node', 'native'), { recursive: true });
  fs.copyFileSync(bridge, path.join(appDir, 'node', 'native', path.basename(bridge)));

  fs.writeFileSync(
    path.join(appDir, 'mahe.sh'),
    '#!/usr/bin/env sh\ncd "$(dirname "$0")"\nexec node node/bin/mahe.js "$@"\n',
    'utf8',
  );
  try {
    fs.chmodSync(path.join(appDir, 'mahe.sh'), 0o755);
    fs.chmodSync(path.join(appDir, 'node', 'bin', 'mahe.js'), 0o755);
  } catch {
    // 忽略
  }
  fs.writeFileSync(
    path.join(appDir, 'mahe.bat'),
    '@echo off\ncd /d "%~dp0"\nnode node\\bin\\mahe.js %*\n',
    'utf8',
  );
  fs.writeFileSync(path.join(appDir, 'install.sh'), posixInstallScript(), 'utf8');
  try {
    fs.chmodSync(path.join(appDir, 'install.sh'), 0o755);
  } catch {
    // 忽略
  }
  fs.writeFileSync(path.join(appDir, 'install.ps1'), windowsInstallScript(), 'utf8');
  fs.writeFileSync(
    path.join(appDir, 'README.txt'),
    'MAHE 分布式 AI 训练终端\n' +
      '需要 Node.js 18+ 与已构建的 C++ 桥接程序（已包含）。\n' +
      '安装：Windows 运行 install.ps1；Linux/macOS 运行 sh install.sh。\n' +
      '启动：mahe（或 mahe.bat / mahe.sh），默认进入交互式控制台。\n' +
      '自测：mahe --test --rounds 2；子端：mahe worker --master <IP>。\n',
    'utf8',
  );
  log(`便携分发目录：${appDir}`);
  log('安装脚本：Windows → install.ps1；Linux/macOS → install.sh');
}

// =========================================================================

function parseBuildArgs(argv) {
  const opts = {
    compiler: null,
    noAsm: false,
    test: false,
    noBridge: false,
    clean: false,
    buildCluster: false,
    systems: null,
    masterIndex: 0,
    bundle: false,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--compiler') opts.compiler = argv[++i];
    else if (a.startsWith('--compiler=')) opts.compiler = a.slice('--compiler='.length);
    else if (a === '--no-asm') opts.noAsm = true;
    else if (a === '--test') opts.test = true;
    else if (a === '--no-bridge' || a === '--no-ext') opts.noBridge = true;
    else if (a === '--clean') opts.clean = true;
    else if (a === '--build-cluster') opts.buildCluster = true;
    else if (a === '--systems') opts.systems = argv[++i];
    else if (a.startsWith('--systems=')) opts.systems = a.slice('--systems='.length);
    else if (a === '--master-index') opts.masterIndex = Number(argv[++i]);
    else if (a.startsWith('--master-index=')) {
      opts.masterIndex = Number(a.slice('--master-index='.length));
    } else if (a === '--bundle') opts.bundle = true;
    else if (a === '--help' || a === '-h') {
      process.stdout.write(
        'MAHE 构建系统\n' +
          '用法：node build.js [选项]\n' +
          '  --test                构建并运行 C++ 单测\n' +
          '  --bundle              生成便携分发目录与安装脚本\n' +
          '  --build-cluster --systems "linux-x86_64,windows-x86_64" --master-index 0\n' +
          '  --no-asm              强制标量内核\n' +
          '  --no-bridge           不构建 Node 桥接程序\n' +
          '  --compiler <cxx>      指定 C++ 编译器\n' +
          '  --clean               清理构建产物\n',
      );
      process.exit(0);
    } else {
      throw new Error(`未知参数：${a}`);
    }
  }
  return opts;
}

function main() {
  const args = parseBuildArgs(process.argv.slice(2));

  if (args.clean) {
    fs.rmSync(BUILD, { recursive: true, force: true });
    for (const name of ['mahe-bridge', 'mahe-bridge.exe']) {
      fs.rmSync(path.join(NATIVE_OUT, name), { force: true });
    }
    log('已清理');
    return;
  }

  if (args.buildCluster) {
    if (!args.systems) throw new Error('--build-cluster 需要配合 --systems 指定设备列表');
    const systems = parseSystems(args.systems);
    log(`集群打包：${systems.length} 台设备，master 索引 ${args.masterIndex}`);
    buildCluster(systems, args.masterIndex, args.noAsm, args.compiler);
    return;
  }

  fs.mkdirSync(BUILD, { recursive: true });
  const cxx = findCompiler(args.compiler);
  log(`平台：${process.platform} ${process.arch}，编译器：${cxx}`);

  if (args.bundle) {
    bundleApp(cxx, args.noAsm);
    return;
  }

  const { objs, asmObj } = buildCoreAndBridge(cxx, args.noAsm);

  if (args.test) {
    const testBin = buildTests(cxx, objs, asmObj);
    run(testBin, [], { env: cleanEnv() });
  }

  if (!args.noBridge) {
    buildBridge(cxx, objs, asmObj);
  }

  log('完成');
}

if (require.main === module) {
  try {
    main();
  } catch (err) {
    process.stderr.write(`[build] 错误：${err.message}\n`);
    process.exitCode = 1;
  }
}

module.exports = {
  ROOT,
  BUILD,
  NATIVE_OUT,
  CORE_SOURCES,
  findCompiler,
  buildCoreAndBridge,
  buildBridge,
  buildTests,
  parseSystems,
  buildCluster,
  bundleApp,
  cleanEnv,
};
