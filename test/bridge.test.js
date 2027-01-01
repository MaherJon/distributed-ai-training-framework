'use strict';

// C++ 核心桥接进程测试：需要先运行 `node build.js` 构建桥接程序。
// 未构建时自动跳过（CI 在 C++ 测试阶段之后会先构建再运行）。

const test = require('node:test');
const assert = require('node:assert/strict');
const { CoreBridge, findBridge } = require('../node/src/bridge');

let available = true;
try {
  findBridge();
} catch {
  available = false;
}

test('桥接进程：内核归约与 SGD 更新', { skip: !available && 'mahe-bridge 尚未构建' }, async () => {
  const bridge = new CoreBridge();
  try {
    assert.equal(await bridge.ping(), 'pong');
    const impl = await bridge.kernelImpl();
    assert.ok(['avx2', 'neon', 'scalar'].includes(impl), impl);

    const dst = new Float32Array([1, 2, 3, 4, 5]);
    const src = new Float32Array([0.5, 0.5, 0.5, 0.5, 0.5]);
    const sum = await bridge.reduceAdd(dst, src);
    assert.deepEqual(Array.from(sum), [1.5, 2.5, 3.5, 4.5, 5.5]);

    const param = new Float32Array([1, 2, 3]);
    const grad = new Float32Array([0.1, 0.2, 0.3]);
    const updated = await bridge.sgdUpdate(param, grad, 0.5);
    assert.ok(Math.abs(updated[0] - 0.95) < 1e-5);
    assert.ok(Math.abs(updated[1] - 1.9) < 1e-5);
    assert.ok(Math.abs(updated[2] - 2.85) < 1e-5);
    assert.equal(param[0], 1); // 不修改调用方缓冲
  } finally {
    await bridge.close();
  }
});

test('桥接进程：Master/Worker 握手与调度器', { skip: !available && 'mahe-bridge 尚未构建' }, async () => {
  const base = 48100 + (process.pid % 500);
  const master = new CoreBridge();
  const worker = new CoreBridge();
  try {
    assert.equal(
      await master.startMaster({
        clusterName: 'test',
        token: 'secret',
        tcpPort: base,
        udpPort: base + 1,
        enableBeacon: false,
        heartbeatTimeoutMs: 10000,
      }),
      true,
    );
    assert.equal(
      await worker.startWorker({
        name: 'w-test',
        token: 'secret',
        masterHost: '127.0.0.1',
        masterPort: base,
        score: 2.5,
        heartbeatMs: 1000,
        discoveryTimeoutMs: 3000,
      }),
      true,
    );

    let alive = 0;
    for (let i = 0; i < 100 && alive < 1; i++) {
      alive = await master.schedulerAliveCount();
      if (alive < 1) await new Promise((r) => setTimeout(r, 50));
    }
    assert.equal(alive, 1);

    const nodes = await master.schedulerNodes();
    assert.equal(nodes.length, 1);
    assert.equal(nodes[0].name, 'w-test');
    assert.equal(nodes[0].alive, true);

    const split = await master.schedulerWeightedSplit(1000);
    assert.equal(split.get(nodes[0].id), 1000);

    let wid = 0;
    for (let i = 0; i < 100 && wid === 0; i++) {
      wid = await worker.selfId();
      if (wid === 0) await new Promise((r) => setTimeout(r, 50));
    }
    assert.ok(wid > 0);
  } finally {
    await worker.close();
    await master.close();
  }
});
