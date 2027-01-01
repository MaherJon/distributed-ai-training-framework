'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const npz = require('../node/src/npz');

test('encodeCheckpoint 生成 ZIP 容器与 NPY 条目', () => {
  const params = new Float32Array([0.5, -1.25, 2.0]);
  const buf = npz.encodeCheckpoint(params, 7);
  assert.equal(buf.readUInt32LE(0), 0x04034b50); // ZIP local header
  const text = buf.toString('latin1');
  assert.ok(text.includes('params.npy'));
  assert.ok(text.includes('round.npy'));
  assert.ok(text.includes("'descr': '<f4'"));
  assert.ok(text.includes("'shape': (3,)"));
  assert.ok(text.includes("'descr': '<i8'"));
  // 找到 params.npy 的本地文件头，校验 NPY 头与数据区
  const nameIdx = text.indexOf('params.npy');
  const localStart = buf.lastIndexOf(Buffer.from([0x50, 0x4b, 0x03, 0x04]), nameIdx);
  const npyStart = localStart + 30 + 'params.npy'.length;
  assert.equal(buf.toString('latin1', npyStart, npyStart + 6), '\x93NUMPY');
  const headerLen = buf.readUInt16LE(npyStart + 8);
  const dataStart = npyStart + 10 + headerLen;
  assert.equal(buf.readFloatLE(dataStart), 0.5);
  assert.equal(buf.readFloatLE(dataStart + 4), -1.25);
});

test('crc32 对已知输入正确', () => {
  assert.equal(npz.crc32(Buffer.from('123456789')), 0xcbf43926);
});
