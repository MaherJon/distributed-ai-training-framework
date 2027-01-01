'use strict';

// 纯 Node 实现的 .npz 检查点写出（ZIP store + NPY v1），与 NumPy 兼容。
// 内容：params.npy（float32 一维全局参数）、round.npy（int64 标量）。

const fs = require('node:fs');
const path = require('node:path');

let crcTable = null;

function crc32(buf) {
  if (!crcTable) {
    crcTable = new Uint32Array(256);
    for (let n = 0; n < 256; n++) {
      let c = n;
      for (let k = 0; k < 8; k++) {
        c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
      }
      crcTable[n] = c >>> 0;
    }
  }
  let crc = 0xffffffff;
  for (let i = 0; i < buf.length; i++) {
    crc = crcTable[(crc ^ buf[i]) & 0xff] ^ (crc >>> 8);
  }
  return (crc ^ 0xffffffff) >>> 0;
}

function npyBuffer(descr, shape, data) {
  let shapeStr;
  if (shape.length === 0) shapeStr = '()';
  else if (shape.length === 1) shapeStr = `(${shape[0]},)`;
  else shapeStr = `(${shape.join(', ')})`;
  const header = `{'descr': '${descr}', 'fortran_order': False, 'shape': ${shapeStr}, }`;
  const prefixLen = 10;
  const total = prefixLen + header.length + 1;
  const pad = (64 - (total % 64)) % 64;
  const headerStr = header + ' '.repeat(pad) + '\n';
  const out = Buffer.alloc(prefixLen + headerStr.length + data.length);
  out.write('\x93NUMPY', 0, 'latin1');
  out[6] = 1;
  out[7] = 0;
  out.writeUInt16LE(headerStr.length, 8);
  out.write(headerStr, 10, 'latin1');
  data.copy(out, 10 + headerStr.length);
  return out;
}

function zipStore(entries) {
  const chunks = [];
  const central = [];
  let offset = 0;
  const dosTime = 0;
  const dosDate = 0x0021; // 1980-01-01
  for (const { name, data } of entries) {
    const nameBuf = Buffer.from(name, 'utf8');
    const crc = crc32(data);
    const local = Buffer.alloc(30 + nameBuf.length);
    local.writeUInt32LE(0x04034b50, 0);
    local.writeUInt16LE(20, 4);
    local.writeUInt16LE(0, 6);
    local.writeUInt16LE(0, 8);
    local.writeUInt16LE(dosTime, 10);
    local.writeUInt16LE(dosDate, 12);
    local.writeUInt32LE(crc, 14);
    local.writeUInt32LE(data.length, 18);
    local.writeUInt32LE(data.length, 22);
    local.writeUInt16LE(nameBuf.length, 26);
    local.writeUInt16LE(0, 28);
    nameBuf.copy(local, 30);
    chunks.push(local, data);

    const cd = Buffer.alloc(46 + nameBuf.length);
    cd.writeUInt32LE(0x02014b50, 0);
    cd.writeUInt16LE(20, 4);
    cd.writeUInt16LE(20, 6);
    cd.writeUInt16LE(0, 8);
    cd.writeUInt16LE(0, 10);
    cd.writeUInt16LE(dosTime, 12);
    cd.writeUInt16LE(dosDate, 14);
    cd.writeUInt32LE(crc, 16);
    cd.writeUInt32LE(data.length, 20);
    cd.writeUInt32LE(data.length, 24);
    cd.writeUInt16LE(nameBuf.length, 28);
    cd.writeUInt16LE(0, 30);
    cd.writeUInt16LE(0, 32);
    cd.writeUInt16LE(0, 34);
    cd.writeUInt16LE(0, 36);
    cd.writeUInt32LE(0, 38);
    cd.writeUInt32LE(offset, 42);
    nameBuf.copy(cd, 46);
    central.push(cd);
    offset += local.length + data.length;
  }
  const centralBuf = Buffer.concat(central);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0);
  end.writeUInt16LE(0, 4);
  end.writeUInt16LE(0, 6);
  end.writeUInt16LE(entries.length, 8);
  end.writeUInt16LE(entries.length, 10);
  end.writeUInt32LE(centralBuf.length, 12);
  end.writeUInt32LE(offset, 16);
  end.writeUInt16LE(0, 20);
  return Buffer.concat([...chunks, centralBuf, end]);
}

function encodeCheckpoint(params, round) {
  const f32 = Buffer.alloc(params.length * 4);
  for (let i = 0; i < params.length; i++) f32.writeFloatLE(params[i], i * 4);
  const i64 = Buffer.alloc(8);
  i64.writeBigInt64LE(BigInt(Math.trunc(round)), 0);
  return zipStore([
    { name: 'params.npy', data: npyBuffer('<f4', [params.length], f32) },
    { name: 'round.npy', data: npyBuffer('<i8', [], i64) },
  ]);
}

function saveCheckpoint(filePath, params, round) {
  const target = path.resolve(filePath);
  fs.mkdirSync(path.dirname(target), { recursive: true });
  fs.writeFileSync(target, encodeCheckpoint(params, round));
}

module.exports = { saveCheckpoint, encodeCheckpoint, npyBuffer, zipStore, crc32 };
