'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const wire = require('../node/src/wire');

test('pack / unpack 元数据与二进制负载', () => {
  const meta = { task_id: 3, round: 2, shard_offset: 0, shard_len: 100, lr: 0.5 };
  const blob = wire.vecToBlob(new Float32Array([1.5, -2.25, 3.0]));
  const payload = wire.pack(meta, blob);
  const { meta: gotMeta, blob: gotBlob } = wire.unpack(payload);
  assert.deepEqual(gotMeta, meta);
  assert.deepEqual(Array.from(wire.blobToVec(gotBlob)), [1.5, -2.25, 3.0]);
});

test('unpack 对过短负载报错', () => {
  assert.throws(() => wire.unpack(Buffer.from([1, 2, 3])), /too short/);
});

test('blob 小端编码与解码往返', () => {
  const vec = new Float32Array([0.1, -0.2, 12345.5]);
  const blob = wire.vecToBlob(vec);
  assert.equal(blob.length, 12);
  assert.equal(blob.readFloatLE(0), vec[0]);
  const back = wire.blobToVec(blob);
  assert.deepEqual(Array.from(back), Array.from(vec));
});
