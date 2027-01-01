'use strict';

// npm 安装后钩子：若当前平台尚未构建 C++ 桥接程序，则尽力构建一次。
// 构建失败只给出警告、不阻断安装；CLI 首次运行时会再次提示。

const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');

const ROOT = path.resolve(__dirname, '..', '..');
const exe = process.platform === 'win32' ? 'mahe-bridge.exe' : 'mahe-bridge';
const target = path.join(ROOT, 'node', 'native', exe);

if (fs.existsSync(target) || process.env.MAHE_SKIP_POSTINSTALL === '1') {
  process.exit(0);
}

console.log('[mahe] 首次安装：正在构建 C++ 核心与桥接程序…');
const res = spawnSync(process.execPath, [path.join(ROOT, 'build.js')], {
  cwd: ROOT,
  stdio: 'inherit',
  env: process.env,
});

if (res.error || res.status !== 0) {
  console.warn('[mahe] 警告：C++ 核心桥接程序构建失败。');
  console.warn('[mahe] 请安装 C++17 编译器后，在包目录执行 `node build.js`：');
  console.warn('[mahe]   Windows: MSVC (x64 Native Tools) 或 MSYS2 g++');
  console.warn('[mahe]   Linux:   apt install g++（x86-64 可选安装 nasm 启用 AVX2）');
  console.warn('[mahe]   macOS:   xcode-select --install');
  console.warn('[mahe] 也可用环境变量 MAHE_BRIDGE 指向已有的 mahe-bridge 可执行文件。');
}
process.exit(0);
