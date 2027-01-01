'use strict';

// 子端部署：从 GitHub 拉取源码并在目标机编译、启动 Worker。
// 实现方式：生成引导脚本 + 通过 SSH 执行（BatchMode 密钥认证，不保存密码）。
// 目标机需要：git、Node.js 18+、C++ 编译器与 NASM（缺 NASM 自动标量回退）。

const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawn, execFileSync } = require('node:child_process');

const ROOT = path.resolve(__dirname, '..', '..');
const DEFAULT_REPO = 'https://github.com/MaherJon/distributed-ai-training-framework.git';
const DEFAULT_BRANCH = 'main';
const DEFAULT_TOKEN = 'mahe-demo-token';

function gitOutput(args) {
  try {
    return execFileSync('git', ['-C', ROOT, ...args], {
      encoding: 'utf8',
      timeout: 2000,
      windowsHide: true,
      stdio: ['ignore', 'pipe', 'ignore'],
    }).trim();
  } catch {
    return '';
  }
}

function repoUrl(explicit) {
  if (explicit) return explicit;
  const env = process.env.MAHE_REPO_URL;
  if (env) return env;
  return gitOutput(['remote', 'get-url', 'origin']) || DEFAULT_REPO;
}

function branchName(explicit) {
  if (explicit) return explicit;
  const env = process.env.MAHE_REPO_BRANCH;
  if (env) return env;
  return gitOutput(['branch', '--show-current']) || DEFAULT_BRANCH;
}

class DeployConfig {
  constructor(overrides = {}) {
    this.repo = overrides.repo || DEFAULT_REPO;
    this.branch = overrides.branch || DEFAULT_BRANCH;
    this.master_host = overrides.master_host || overrides.masterHost || '127.0.0.1';
    this.master_port = overrides.master_port || overrides.masterPort || 47820;
    this.token = overrides.token || DEFAULT_TOKEN;
    this.workdir = overrides.workdir || '~/.mahe/src';
    this.hidden = overrides.hidden || 32;
  }
}

function shQuote(value) {
  return `'${String(value).replace(/'/g, "'\\''")}'`;
}

function psQuote(value) {
  return `'${String(value).replace(/'/g, "''")}'`;
}

function posixRoot(cfg) {
  if (cfg.workdir && !cfg.workdir.startsWith('~')) return shQuote(cfg.workdir);
  return '"$HOME/.mahe/src"';
}

function posixScript(cfg) {
  const repo = shQuote(cfg.repo);
  const branch = shQuote(cfg.branch);
  const master = shQuote(cfg.master_host);
  const token = shQuote(cfg.token);
  const root = posixRoot(cfg);
  return `#!/usr/bin/env sh
# MAHE Worker 自动部署脚本（由 Master 生成，可重复执行）
set -eu

REPO=${repo}
BRANCH=${branch}
ROOT=${root}
MASTER=${master}
PORT=${cfg.master_port}
TOKEN=${token}
HIDDEN=${cfg.hidden}

echo "[MAHE] 目标机：$(uname -s) $(uname -m)"
if ! command -v git >/dev/null 2>&1; then
  echo "[ERROR] 未找到 git，请先安装：apt install git / brew install git"
  exit 1
fi
if ! command -v node >/dev/null 2>&1; then
  echo "[ERROR] 未找到 node（需要 18+），请先安装 Node.js"
  exit 1
fi

if [ -d "$ROOT/.git" ]; then
  echo "[MAHE] 更新源码：$ROOT ($BRANCH)"
  git -C "$ROOT" fetch --depth 1 origin "$BRANCH"
  git -C "$ROOT" checkout -B "$BRANCH" FETCH_HEAD
else
  echo "[MAHE] 拉取源码：$REPO ($BRANCH)"
  mkdir -p "$(dirname "$ROOT")"
  git clone --depth 1 --branch "$BRANCH" "$REPO" "$ROOT"
fi

cd "$ROOT"
echo "[MAHE] 编译 C++ 核心与桥接程序…"
node build.js

mkdir -p "$HOME/.mahe/logs"
if [ -f "$HOME/.mahe/logs/worker.pid" ]; then
  kill "$(cat "$HOME/.mahe/logs/worker.pid")" 2>/dev/null || true
fi
echo "[MAHE] 启动 Worker…"
nohup node node/bin/mahe.js worker --master "$MASTER" --master-port "$PORT" --token "$TOKEN" --hidden "$HIDDEN" \\
  >"$HOME/.mahe/logs/worker.log" 2>&1 &
echo $! >"$HOME/.mahe/logs/worker.pid"
echo "[OK] Worker 已启动，pid=$(cat "$HOME/.mahe/logs/worker.pid")"
echo "[OK] 日志：$HOME/.mahe/logs/worker.log"
`;
}

function windowsScript(cfg) {
  const repo = psQuote(cfg.repo);
  const branch = psQuote(cfg.branch);
  const master = psQuote(cfg.master_host);
  const token = psQuote(cfg.token);
  return `# MAHE Worker 自动部署脚本（由 Master 生成，可重复执行）
$ErrorActionPreference = 'Stop'
$Repo = ${repo}
$Branch = ${branch}
$Master = ${master}
$Port = ${cfg.master_port}
$Token = ${token}
$Hidden = ${cfg.hidden}
$Root = Join-Path $env:USERPROFILE '.mahe\\src'

Write-Host "[MAHE] 目标机：Windows $([Environment]::OSVersion.VersionString)"
if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    throw "[ERROR] 未找到 git，请先安装 Git for Windows"
}
if (-not (Get-Command node -ErrorAction SilentlyContinue)) {
    throw "[ERROR] 未找到 Node.js（需要 18+）"
}

if (Test-Path (Join-Path $Root '.git')) {
    Write-Host "[MAHE] 更新源码：$Root ($Branch)"
    git -C $Root fetch --depth 1 origin $Branch
    git -C $Root checkout -B $Branch FETCH_HEAD
} else {
    Write-Host "[MAHE] 拉取源码：$Repo ($Branch)"
    New-Item -ItemType Directory -Force (Split-Path $Root) | Out-Null
    git clone --depth 1 --branch $Branch $Repo $Root
}

Set-Location $Root
Write-Host "[MAHE] 编译 C++ 核心与桥接程序…"
node build.js
if ($LASTEXITCODE -ne 0) { throw "[ERROR] 构建失败" }

$logDir = Join-Path $env:USERPROFILE '.mahe\\logs'
New-Item -ItemType Directory -Force $logDir | Out-Null
$nodeExe = (Get-Command node).Source
Write-Host "[MAHE] 启动 Worker…"
Start-Process -WindowStyle Hidden -FilePath $nodeExe -WorkingDirectory $Root -ArgumentList @(
    'node/bin/mahe.js', 'worker', '--master', $Master, '--master-port', "$Port",
    '--token', $Token, '--hidden', "$Hidden"
) -RedirectStandardOutput (Join-Path $logDir 'worker.out.log') \\
  -RedirectStandardError (Join-Path $logDir 'worker.err.log')
Write-Host "[OK] Worker 已启动，日志目录：$logDir"
`;
}

function scriptFor(cfg, platformName) {
  const name = (platformName || 'posix').toLowerCase();
  if (['windows', 'win', 'powershell', 'ps1'].includes(name)) {
    return windowsScript(cfg);
  }
  return posixScript(cfg);
}

function which(cmd) {
  const exts = process.platform === 'win32'
    ? (process.env.PATHEXT || '.EXE;.CMD;.BAT').split(';')
    : [''];
  const dirs = (process.env.PATH || '').split(path.delimiter);
  for (const dir of dirs) {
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

function runSshDeploy(host, cfg, opts = {}) {
  const user = opts.user || '';
  const keyPath = opts.keyPath || null;
  const onLog = opts.onLog || null;
  const timeout = opts.timeout || 1800000;
  const log = (text) => {
    if (onLog) onLog(text);
  };

  return new Promise((resolve, reject) => {
    const ssh = which('ssh');
    if (!ssh) {
      reject(new Error('本机未找到 ssh 客户端，请改用手动部署脚本'));
      return;
    }
    const target = user ? `${user}@${host}` : host;
    const args = [
      '-o', 'BatchMode=yes',
      '-o', 'StrictHostKeyChecking=accept-new',
      '-o', 'ConnectTimeout=8',
    ];
    if (keyPath) {
      const expanded = keyPath.startsWith('~')
        ? path.join(os.homedir(), keyPath.slice(1))
        : keyPath;
      args.push('-i', expanded);
    }
    args.push(target, 'sh -s');

    log(`$ ssh ${target} sh -s`);
    const proc = spawn(ssh, args, {
      stdio: ['pipe', 'pipe', 'pipe'],
      windowsHide: true,
    });
    let timedOut = false;
    const timer = setTimeout(() => {
      timedOut = true;
      try {
        proc.kill();
      } catch {
        // 忽略
      }
      log('[ERROR] 部署超时，已终止');
    }, timeout);

    let buf = '';
    const onData = (chunk) => {
      buf += chunk.toString('utf8');
      let idx;
      while ((idx = buf.indexOf('\n')) >= 0) {
        log(buf.slice(0, idx).replace(/\r$/, ''));
        buf = buf.slice(idx + 1);
      }
    };
    proc.stdout.on('data', onData);
    proc.stderr.on('data', onData);
    proc.on('error', (err) => {
      clearTimeout(timer);
      reject(new Error(`无法启动 ssh：${err.message}`));
    });
    proc.on('close', (code) => {
      clearTimeout(timer);
      if (buf) log(buf.replace(/\r$/, ''));
      if (timedOut) {
        resolve(-1);
        return;
      }
      if (code === 255) {
        log('[ERROR] SSH 连接或认证失败：请确认目标机已安装 SSH 服务，且 Master 已配置免密登录（ssh-copy-id）');
      } else if (code !== 0) {
        log(`[ERROR] 远端部署失败，退出码 ${code}`);
      } else {
        log('[OK] 远端部署完成，Worker 应在数秒内入网');
      }
      resolve(code);
    });

    proc.stdin.write(posixScript(cfg));
    proc.stdin.end();
  });
}

function manualHint(cfg) {
  return [
    '手动部署：执行 `mahe deploy --script posix|windows` 生成脚本，复制到目标机执行；',
    `目标仓库：${cfg.repo}（分支 ${cfg.branch}）`,
    '脚本会执行：git 浅克隆 → node build.js 编译 C++ 核心 → 后台启动 Worker。',
  ].join('\n');
}

module.exports = {
  ROOT,
  DEFAULT_REPO,
  DEFAULT_BRANCH,
  DEFAULT_TOKEN,
  DeployConfig,
  repoUrl,
  branchName,
  posixScript,
  windowsScript,
  scriptFor,
  runSshDeploy,
  manualHint,
  shQuote,
  psQuote,
};
