'use strict';

// 局域网扫描的纯函数测试：设备归类、候选过滤与身份信息整理（不访问网络）。

const test = require('node:test');
const assert = require('node:assert/strict');
const scan = require('../node/src/lan_scan');

test('normalizeMac 接受常见写法', () => {
  assert.equal(scan.normalizeMac('00-1A-2B-3C-4D-5E'), '00:1a:2b:3c:4d:5e');
  assert.equal(scan.normalizeMac('0:1a:2b:3c:4d:5e'), '00:1a:2b:3c:4d:5e');
  assert.equal(
    scan.normalizeMac('at 00:11:22:33:44:55 on en0'),
    '00:11:22:33:44:55',
  );
});

test('normalizeMac 拒绝无效地址、全零、广播与组播', () => {
  for (const raw of [
    '',
    'zz:zz:zz',
    '00:00:00:00:00:00',
    'ff:ff:ff:ff:ff:ff',
    '01:00:5e:00:00:01',
  ]) {
    assert.equal(scan.normalizeMac(raw), '', raw);
  }
});

test('macVendor 按 OUI 推断厂商', () => {
  assert.equal(scan.macVendor('00:14:22:aa:bb:cc'), 'Dell');
  assert.equal(scan.macVendor('8c:85:90:aa:bb:cc'), 'Apple');
  assert.equal(scan.macVendor('b8:27:eb:00:00:01'), 'Raspberry Pi');
  assert.equal(scan.macVendor('de:ad:be:ef:00:01'), '');
  assert.equal(scan.macVendor(''), '');
});

test('classify 按端口推断系统', () => {
  assert.deepEqual(scan.classify([445]), ['windows', 'Windows 主机']);
  assert.deepEqual(scan.classify([3389]), ['windows', 'Windows 主机']);
  assert.deepEqual(scan.classify([22]), ['linux', 'Linux / Unix 主机']);
  assert.deepEqual(scan.classify([548]), ['macos', 'macOS 主机']);
  assert.deepEqual(scan.classify([]), ['unknown', '未知设备']);
});

test('kindOf 识别打印机、路由器、手机、NAS 与电脑', () => {
  assert.equal(scan.kindOf('', '', '', [9100])[0], 'printer');
  assert.equal(scan.kindOf('TP-Link', '', '', [])[0], 'router');
  assert.equal(scan.kindOf('', 'HOME-ROUTER', '', [])[0], 'router');
  assert.equal(scan.kindOf('Apple', '', '', [])[0], 'apple');
  assert.equal(scan.kindOf('Samsung', '', '', [])[0], 'phone');
  assert.equal(scan.kindOf('Synology', '', '', [445])[0], 'nas');
  assert.equal(scan.kindOf('Dell', '', '', [])[0], 'computer');
  assert.equal(scan.kindOf('', '', '', [])[0], 'unknown');
});

test('kindOf 不把开放 SSH 的 Apple 机器误判为手机', () => {
  const [kind, label] = scan.kindOf('Apple', 'mac-studio', '', [22]);
  assert.equal(kind, 'computer');
  assert.equal(label, 'Linux / Unix 主机');
});

test('deployChannel 判定部署通道', () => {
  assert.deepEqual(scan.deployChannel('computer', [22]).slice(0, 2), ['ssh', true]);
  assert.deepEqual(scan.deployChannel('computer', [5985]).slice(0, 2), ['winrm', false]);
  assert.deepEqual(scan.deployChannel('computer', [445]).slice(0, 2), ['manual', false]);
  assert.deepEqual(scan.deployChannel('router', [22]).slice(0, 2), ['none', false]);
  assert.deepEqual(scan.deployChannel('printer', [9100]).slice(0, 2), ['none', false]);
});

test('describe 识别可自动部署的候选设备', () => {
  const dev = scan.describe('192.168.1.20', {
    latency_ms: 3.2,
    hostname: 'DESKTOP-ABC',
    mac: '00:14:22:aa:bb:cc',
    ports: [22, 445],
  });
  assert.equal(dev.name, 'DESKTOP-ABC');
  assert.equal(dev.vendor, 'Dell');
  assert.equal(dev.os, 'windows');
  assert.equal(dev.kind, 'computer');
  assert.equal(dev.channel, 'ssh');
  assert.equal(dev.deployable, true);
  assert.equal(dev.candidate, true);
  assert.ok(dev.note.includes('SSH'));
});

test('describe 对 WinRM 设备标记候选但需手动', () => {
  const dev = scan.describe('192.168.1.21', {
    latency_ms: 5.0,
    hostname: 'OFFICE-PC',
    mac: 'b8:2a:72:11:22:33',
    ports: [3389, 5985],
  });
  assert.equal(dev.channel, 'winrm');
  assert.equal(dev.deployable, false);
  assert.equal(dev.candidate, true);
});

test('describe 识别已运行 MAHE 的设备', () => {
  const dev = scan.describe('192.168.1.30', {
    latency_ms: 1.0,
    hostname: 'RACK-NODE',
    mac: '1c:87:2c:00:00:01',
    ports: [scan.MAHE_PORT],
  });
  assert.equal(dev.mahe, true);
  assert.equal(dev.candidate, true);
  assert.ok(dev.note.includes('MAHE'));
});

test('describe 默认隐藏打印机与手机', () => {
  const printer = scan.describe('192.168.1.40', {
    latency_ms: 2.0,
    netbios: 'HP-LaserJet',
    mac: '00:1e:8f:aa:bb:cc',
    ports: [9100],
  });
  assert.equal(printer.kind, 'printer');
  assert.equal(printer.candidate, false);
  assert.ok(printer.note.includes('非训练目标'));

  const phone = scan.describe('192.168.1.41', {
    latency_ms: 9.0,
    mac: '8c:85:90:aa:bb:cc',
    ports: [],
  });
  assert.equal(phone.kind, 'apple');
  assert.equal(phone.candidate, false);
  assert.equal(phone.deployable, false);
});

test('describe 对未知设备使用默认名称而非 IP', () => {
  const dev = scan.describe('192.168.1.50', { latency_ms: 12.0 });
  assert.equal(dev.name, '未命名设备');
  assert.equal(dev.kind, 'unknown');
  assert.equal(dev.candidate, false);
  assert.deepEqual(dev.ports, []);
  assert.notEqual(dev.name, dev.ip);
});

test('describe 在缺少主机名时用厂商命名', () => {
  const dev = scan.describe('192.168.1.60', {
    latency_ms: 1.0,
    mac: '00:14:22:aa:bb:cc',
  });
  assert.equal(dev.name, 'Dell 设备');
  assert.equal(dev.candidate, true);
  assert.equal(dev.channel, 'manual');
});

test('describe 对端口排序并去重', () => {
  const dev = scan.describe('192.168.1.80', {
    latency_ms: 1.0,
    ports: ['445', 22, 22],
  });
  assert.deepEqual(dev.ports, [22, 445]);
});

test('CIDR 与私有网段判断', () => {
  const net = scan.parseCidr('192.168.1.0/24');
  assert.equal(net.bits, 24);
  assert.equal(net.size, 256);
  assert.equal(scan.isPrivateIp('192.168.1.10'), true);
  assert.equal(scan.isPrivateIp('10.0.0.5'), true);
  assert.equal(scan.isPrivateIp('172.16.0.1'), true);
  assert.equal(scan.isPrivateIp('8.8.8.8'), false);
  assert.equal(scan.isPrivateIp('127.0.0.1'), false);
  assert.equal(scan.isValidIpv4('192.168.1.999'), false);
});
