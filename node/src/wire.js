'use strict';

// 任务/梯度负载的二级封装：8B 头(json_len, blob_len) + json + 原始字节。
// C++ 帧协议只负责传输，本模块定义负载内部布局（v1）：
//   [0..3] json_len u32le
//   [4..7] blob_len u32le
//   ...    json (UTF-8)
//   ...    blob (float32 小端数组等)

function pack(meta, blob = Buffer.alloc(0)) {
  const head = Buffer.from(JSON.stringify(meta), 'utf8');
  const body = Buffer.isBuffer(blob) ? blob : Buffer.from(blob);
  const out = Buffer.alloc(8 + head.length + body.length);
  out.writeUInt32LE(head.length, 0);
  out.writeUInt32LE(body.length, 4);
  head.copy(out, 8);
  body.copy(out, 8 + head.length);
  return out;
}

function unpack(payload) {
  const buf = Buffer.isBuffer(payload) ? payload : Buffer.from(payload);
  if (buf.length < 8) throw new Error('payload too short');
  const jsonLen = buf.readUInt32LE(0);
  const blobLen = buf.readUInt32LE(4);
  const jsonEnd = 8 + jsonLen;
  if (jsonEnd > buf.length) throw new Error('payload json truncated');
  const meta = JSON.parse(buf.subarray(8, jsonEnd).toString('utf8'));
  const blobEnd = Math.min(buf.length, jsonEnd + blobLen);
  const blob = buf.subarray(jsonEnd, blobEnd);
  return { meta, blob };
}

function vecToBlob(vec) {
  const out = Buffer.alloc(vec.length * 4);
  for (let i = 0; i < vec.length; i++) out.writeFloatLE(vec[i], i * 4);
  return out;
}

function blobToVec(blob) {
  const buf = Buffer.isBuffer(blob) ? blob : Buffer.from(blob);
  const n = Math.floor(buf.length / 4);
  const out = new Float32Array(n);
  for (let i = 0; i < n; i++) out[i] = buf.readFloatLE(i * 4);
  return out;
}

module.exports = { pack, unpack, vecToBlob, blobToVec };
