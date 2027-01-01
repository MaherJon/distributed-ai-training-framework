'use strict';

// Worker 节点：入网、接收任务、本地多步训练、回传参数差值(Δ)。

const data = require('./data');
const wire = require('./wire');
const { MLP } = require('./model');
const { createRng } = require('./rng');
const { MSG } = require('./bridge');
const { createLogger } = require('./logger');

const log = createLogger('mahe.worker');

// 简易算力基准：矩阵乘耗时 → 相对分数（越大越快）。
function microBenchmark() {
  const N = 128;
  const rng = createRng(12345);
  const a = new Float32Array(N * N);
  const b = new Float32Array(N * N);
  const c = new Float32Array(N * N);
  for (let i = 0; i < N * N; i++) {
    a[i] = rng.normal();
    b[i] = rng.normal();
  }
  const mul = () => {
    for (let i = 0; i < N; i++) {
      for (let k = 0; k < N; k++) {
        const aik = a[i * N + k];
        const boff = k * N;
        const coff = i * N;
        for (let j = 0; j < N; j++) c[coff + j] += aik * b[boff + j];
      }
    }
  };
  mul(); // warmup
  const reps = 10;
  const t0 = process.hrtime.bigint();
  for (let r = 0; r < reps; r++) mul();
  const dt = Number(process.hrtime.bigint() - t0) / 1e9;
  return Math.round((reps / Math.max(dt, 1e-6)) * 1000) / 1000;
}

class WorkerNode {
  constructor(core, { hidden = 32, seed = 0 } = {}) {
    this.core = core;
    this.hidden = hidden;
    this.seed = seed;
    this.stopFlag = false;
    this._dataset = null;
    this._datasetSig = '';
    core.setMessageHandler((nodeId, msg) => this._onMessage(nodeId, msg));
  }

  // 按任务下发的描述符生成（并缓存）本地数据集。
  _datasetFor(spec) {
    const sig = data.dumps(spec);
    if (!this._dataset || sig !== this._datasetSig) {
      this._dataset = data.make(spec);
      this._datasetSig = sig;
    }
    return this._dataset;
  }

  // 本地多步训练（FedAvg 式，返回 Δ 与本地 loss）
  async trainLocal(paramsVec, X, y, kSteps, batch, lr, nFeatures, nClasses) {
    const model = new MLP(nFeatures, this.hidden, nClasses, this.seed);
    model.loadVector(paramsVec);
    const before = model.toVector();
    const n = y.length;
    const rng = createRng((this.seed + 1) >>> 0);
    let loss = 0;
    for (let step = 0; step < kSteps; step++) {
      const m = Math.min(batch, n);
      const Xb = new Float32Array(m * nFeatures);
      const yb = new Int32Array(m);
      for (let i = 0; i < m; i++) {
        const idx = rng.int(n);
        const off = idx * nFeatures;
        for (let j = 0; j < nFeatures; j++) Xb[i * nFeatures + j] = X[off + j];
        yb[i] = y[idx];
      }
      const res = model.lossAndGrads(Xb, yb);
      loss = res.loss;
      // 原地更新走 C++ 汇编内核（通过桥接进程）
      const vec = await this.core.sgdUpdate(model.toVector(), res.grads, lr);
      model.loadVector(vec);
    }
    const after = model.toVector();
    const delta = new Float32Array(after.length);
    for (let i = 0; i < after.length; i++) delta[i] = after[i] - before[i];
    return { delta, loss };
  }

  _onMessage(nodeId, msg) {
    if (msg.type === MSG.TASK_ASSIGN) {
      this._handleTask(msg).catch((err) => {
        log.error('任务处理失败：%s', err.message);
      });
    } else if (msg.type === MSG.BYE) {
      log.info('收到 BYE，退出');
      this.stopFlag = true;
    }
  }

  async _handleTask(msg) {
    const { meta, blob } = wire.unpack(msg.payload);
    const roundId = meta.round;
    const taskId = meta.task_id;
    const offset = meta.shard_offset;
    const length = meta.shard_len;
    const params = wire.blobToVec(blob);

    const spec = data.normalize(meta.dataset);
    const ds = this._datasetFor(spec);
    const sh = data.shard(ds.X, ds.y, offset, length, spec.n_features);

    const t0 = process.hrtime.bigint();
    const { delta, loss } = await this.trainLocal(
      params,
      sh.X,
      sh.y,
      meta.k_steps,
      meta.batch,
      meta.lr,
      spec.n_features,
      spec.n_classes,
    );
    const dt = Number(process.hrtime.bigint() - t0) / 1e9;
    log.info(
      'round=%d task=%d shard=[%d,+%d) loss=%.4f 用时=%.2fs',
      roundId,
      taskId,
      offset,
      length,
      loss,
      dt,
    );

    const reply = wire.pack(
      {
        task_id: taskId,
        round: roundId,
        n_samples: length,
        loss,
        train_seconds: dt,
      },
      wire.vecToBlob(delta),
    );
    const ok = await this.core.sendToMaster({
      type: MSG.GRAD_PUSH,
      flags: 0,
      requestId: 0,
      payload: reply,
    });
    if (!ok) log.warn('GRAD_PUSH 发送失败（背压或断线）');
    await this.core.sendToMaster({
      type: MSG.TASK_ACK,
      flags: 0,
      requestId: 0,
      payload: wire.pack({ task_id: taskId }),
    });
  }
}

module.exports = { WorkerNode, microBenchmark };
