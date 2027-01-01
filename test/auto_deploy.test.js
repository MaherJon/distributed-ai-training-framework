'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const auto = require('../node/src/auto_deploy');

const DEVICES = [
  { name: 'pc-ssh', ip: '192.168.1.10', type: 'Linux / Unix 主机', channel: 'ssh', deployable: true, mahe: false, candidate: true, vendor: 'Dell', note: '开放 SSH' },
  { name: 'pc-mahe', ip: '192.168.1.11', type: 'Linux / Unix 主机', channel: 'ssh', deployable: true, mahe: true, candidate: true, vendor: 'HP', note: '已运行 MAHE' },
  { name: 'pc-manual', ip: '192.168.1.12', type: 'Windows 主机', channel: 'manual', deployable: false, mahe: false, candidate: true, vendor: 'Lenovo', note: '未开放 SSH' },
  { name: 'pc-winrm', ip: '192.168.1.13', type: 'Windows 主机', channel: 'winrm', deployable: false, mahe: false, candidate: true, vendor: 'Lenovo', note: '开放 WinRM' },
  { name: 'printer', ip: '192.168.1.14', type: '打印机', channel: 'none', deployable: false, mahe: false, candidate: false, vendor: 'Canon', note: '非训练目标' },
];

test('selectDeployTargets 只选 SSH 可自动部署且未运行 MAHE 的设备', () => {
  const targets = auto.selectDeployTargets(DEVICES);
  assert.deepEqual(targets.map((d) => d.ip), ['192.168.1.10']);

  const withMahe = auto.selectDeployTargets(DEVICES, { includeMahe: true });
  assert.deepEqual(withMahe.map((d) => d.ip), ['192.168.1.10', '192.168.1.11']);

  assert.deepEqual(auto.selectDeployTargets([]), []);
  assert.deepEqual(auto.selectDeployTargets(null), []);
});

test('autoDeployWorkers 扫描、筛选并并发部署合格设备', async () => {
  const calls = [];
  const logs = [];
  let active = 0;
  let maxActive = 0;
  const res = await auto.autoDeployWorkers(
    { subnet: '192.168.1.0/24', user: 'alice', key: '/tmp/id_rsa' },
    {
      deployConfig: { master_host: '192.168.1.1' },
      onLog: (line) => logs.push(line),
      concurrency: 2,
      scan: async (opts) => {
        assert.equal(opts.subnet, '192.168.1.0/24');
        return DEVICES;
      },
      deploy: async (ip, cfg, opts) => {
        calls.push({ ip, cfg, opts });
        active += 1;
        maxActive = Math.max(maxActive, active);
        await new Promise((r) => setTimeout(r, 10));
        active -= 1;
        return ip === '192.168.1.10' ? 0 : 255;
      },
    },
  );

  assert.equal(calls.length, 1);
  assert.equal(calls[0].ip, '192.168.1.10');
  assert.equal(calls[0].cfg.master_host, '192.168.1.1');
  assert.equal(calls[0].opts.user, 'alice');
  assert.equal(calls[0].opts.keyPath, '/tmp/id_rsa');
  assert.equal(res.deployed, 1);
  assert.equal(res.targets.length, 1);
  assert.equal(res.results[0].ok, true);
  assert.equal(res.results[0].code, 0);
  assert.equal(maxActive, 1);
  assert.ok(logs.some((l) => l.includes('可自动部署 1 台')));
  assert.ok(logs.some((l) => l.includes('训练后端已安装并启动')));
});

test('autoDeployWorkers 对多台设备并发部署并汇总成功数', async () => {
  const devices = [
    { ...DEVICES[0], name: 'pc-a', ip: '192.168.1.20' },
    { ...DEVICES[0], name: 'pc-b', ip: '192.168.1.21' },
    { ...DEVICES[0], name: 'pc-c', ip: '192.168.1.22' },
  ];
  let active = 0;
  let maxActive = 0;
  const res = await auto.autoDeployWorkers(
    {},
    {
      deployConfig: {},
      concurrency: 2,
      scan: async () => devices,
      deploy: async (ip) => {
        active += 1;
        maxActive = Math.max(maxActive, active);
        await new Promise((r) => setTimeout(r, 15));
        active -= 1;
        return ip === '192.168.1.22' ? 255 : 0;
      },
    },
  );
  assert.equal(res.targets.length, 3);
  assert.equal(res.deployed, 2);
  assert.equal(maxActive, 2);
  assert.equal(res.results.filter((r) => r.ok).length, 2);
});

test('autoDeployWorkers 无合格设备时返回空结果', async () => {
  const logs = [];
  const res = await auto.autoDeployWorkers(
    {},
    {
      onLog: (l) => logs.push(l),
      scan: async () => DEVICES.filter((d) => d.channel !== 'ssh'),
      deploy: async () => {
        throw new Error('不应调用部署');
      },
    },
  );
  assert.equal(res.deployed, 0);
  assert.equal(res.targets.length, 0);
  assert.equal(res.results.length, 0);
  assert.ok(logs.some((l) => l.includes('可自动部署 0 台')));
});

test('autoDeployWorkers 扫描失败时安全返回', async () => {
  const logs = [];
  const res = await auto.autoDeployWorkers(
    {},
    {
      onLog: (l) => logs.push(l),
      scan: async () => {
        throw new Error('无法确定本机局域网网段');
      },
    },
  );
  assert.equal(res.deployed, 0);
  assert.deepEqual(res.devices, []);
  assert.ok(logs.some((l) => l.includes('扫描失败')));
});

test('autoDeployWorkers 部署异常计入失败且不抛出', async () => {
  const res = await auto.autoDeployWorkers(
    {},
    {
      deployConfig: {},
      scan: async () => [DEVICES[0]],
      deploy: async () => {
        throw new Error('本机未找到 ssh 客户端');
      },
    },
  );
  assert.equal(res.deployed, 0);
  assert.equal(res.results.length, 1);
  assert.equal(res.results[0].ok, false);
  assert.ok(res.results[0].error.includes('ssh'));
});
