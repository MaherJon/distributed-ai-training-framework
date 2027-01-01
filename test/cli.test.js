'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const cli = require('../node/src/cli');
const data = require('../node/src/data');

test('parseArgs 支持短选项、等号与带值选项', () => {
  const opts = cli.parseArgs([
    '--role', 'worker', '--master', '192.168.1.10', '--rounds=5', '-t',
  ]);
  assert.equal(opts.role, 'worker');
  assert.equal(opts.master, '192.168.1.10');
  assert.equal(opts.rounds, '5');
  assert.equal(opts.test, true);
  assert.throws(() => cli.parseArgs(['--master']), /缺少参数值/);
});

test('baseSettings 与默认值', () => {
  const s = cli.baseSettings({});
  assert.equal(s.dataset, data.DEFAULT_DATASET_ID);
  assert.equal(s.rounds, 20);
  assert.equal(s.k_steps, 20);
  assert.equal(s.batch, 64);
  assert.equal(s.lr, 0.5);
  assert.equal(s.min_workers, 1);
  assert.ok(s.model_path.endsWith('.npz'));
});

test('validateSettings 校验边界与数据集', () => {
  const ok = cli.baseSettings({});
  assert.equal(cli.validateSettings(ok), '');
  assert.ok(cli.validateSettings({ ...ok, rounds: 0 }).includes('rounds'));
  assert.ok(cli.validateSettings({ ...ok, k_steps: 99999 }).includes('k_steps'));
  assert.ok(cli.validateSettings({ ...ok, batch: 0 }).includes('batch'));
  assert.ok(cli.validateSettings({ ...ok, lr: 0 }).includes('lr'));
  assert.ok(cli.validateSettings({ ...ok, min_workers: 0 }).includes('min_workers'));
  assert.ok(cli.validateSettings({ ...ok, dataset: 'nope' }).includes('数据集'));
});

test('formatDeviceTable 展示主机名与类型', () => {
  const lines = cli.formatDeviceTable([
    {
      name: 'DESKTOP-ABC',
      type: 'Windows 主机',
      ip: '192.168.1.20',
      vendor: 'Dell',
      mac: '00:14:22:aa:bb:cc',
      channel: 'ssh',
      note: '开放 SSH，可自动拉取源码并编译',
    },
  ]);
  assert.equal(lines.length, 3);
  assert.ok(lines[2].includes('DESKTOP-ABC'));
  assert.ok(lines[2].includes('Windows 主机'));
  assert.ok(lines[2].includes('192.168.1.20'));
});

test('helpText 覆盖主要子命令', () => {
  const help = cli.helpText();
  for (const word of ['console', 'train', 'worker', 'scan', 'deploy', 'datasets', 'ask']) {
    assert.ok(help.includes(word), word);
  }
});
