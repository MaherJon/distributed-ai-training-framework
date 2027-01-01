'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const deployer = require('../node/src/deployer');

test('DeployConfig 默认值', () => {
  const cfg = new deployer.DeployConfig();
  assert.equal(cfg.master_port, 47820);
  assert.equal(cfg.hidden, 32);
  assert.equal(cfg.token, deployer.DEFAULT_TOKEN);
});

test('POSIX 部署脚本使用 Node 构建与启动 Worker', () => {
  const cfg = new deployer.DeployConfig({
    repo: 'https://example.com/mahe.git',
    branch: 'main',
    master_host: '192.168.1.10',
    token: 'secret',
  });
  const script = deployer.posixScript(cfg);
  assert.ok(script.includes("BRANCH='main'"));
  assert.ok(script.includes('git clone --depth 1 --branch "$BRANCH" "$REPO" "$ROOT"'));
  assert.ok(script.includes('node build.js'));
  assert.ok(script.includes('node node/bin/mahe.js worker'));
  assert.ok(script.includes("MASTER='192.168.1.10'"));
  assert.ok(script.includes("TOKEN='secret'"));
  assert.ok(script.includes('--master "$MASTER"'));
  assert.ok(script.includes('--token "$TOKEN"'));
  assert.ok(!script.includes('pip install'));
  assert.ok(!script.includes('python'));
});

test('Windows 部署脚本检查 Node.js 并启动 Worker', () => {
  const cfg = new deployer.DeployConfig({
    repo: 'https://example.com/mahe.git',
    branch: 'dev',
    master_host: '192.168.1.10',
  });
  const script = deployer.windowsScript(cfg);
  assert.ok(script.includes('Get-Command node'));
  assert.ok(script.includes('node build.js'));
  assert.ok(script.includes("'node/bin/mahe.js'"));
  assert.ok(script.includes("'worker'"));
  assert.ok(!script.includes('python'));
});

test('scriptFor 按平台分派', () => {
  const cfg = new deployer.DeployConfig();
  assert.ok(deployer.scriptFor(cfg, 'posix').startsWith('#!/usr/bin/env sh'));
  assert.ok(deployer.scriptFor(cfg, 'windows').includes('Get-Command node'));
  assert.ok(deployer.scriptFor(cfg, 'ps1').includes('Get-Command node'));
});

test('引号转义', () => {
  assert.equal(deployer.psQuote("a'b"), "'a''b'");
  assert.equal(deployer.shQuote("a'b"), "'a'\\''b'");
});
