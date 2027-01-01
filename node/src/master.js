'use strict';

// Master / 参数服务器：加权分片派发、Δ 加权聚合（C++ SIMD 内核）、评估与检查点。

const data = require('./data');
const wire = require('./wire');
const { MLP } = require('./model');
const { MSG } = require('./bridge');
const { saveCheckpoint } = require('./npz');
const { createLogger } = require('./logger');

const log = createLogger('mahe.master');

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function round4(x) {
  return Math.round(x * 10000) / 10000;
}

class ParameterServer {
  // FedAvg 式加权聚合：new_params = params + Σ (n_i/N) · Δ_i
  constructor(vecSize, core) {
    this.core = core;
    this.params = new Float32Array(vecSize);
    this.round = 0;
  }

  async aggregate(deltas) {
    const total = deltas.reduce((sum, item) => sum + item.n, 0);
    if (total === 0) return;
    let acc = new Float32Array(this.params.length);
    for (const { n, delta } of deltas) {
      const w = n / total;
      const scaled = new Float32Array(delta.length);
      for (let i = 0; i < delta.length; i++) scaled[i] = delta[i] * w;
      acc = await this.core.reduceAdd(acc, scaled);
    }
    this.params = await this.core.reduceAdd(this.params, acc);
    this.round += 1;
  }
}

class MasterNode {
  constructor(core, { hidden = 32, dataset = null, onEvent = null } = {}) {
    this.core = core;
    this.hidden = hidden;
    this.onEvent = onEvent || (() => {});
    this.dataset = data.normalize(dataset);
    this._roundDeltas = new Map();
    this.stopFlag = false;
    this._buildModel();

    core.setMessageHandler((nodeId, msg) => this._onMessage(nodeId, msg));
    core.setOnNodeJoin((n) => {
      this._emit({
        type: 'node_join',
        id: n.id,
        name: n.name,
        cores: n.cores,
        score: n.score,
      });
    });
    core.setOnNodeDead((n) => {
      this._emit({ type: 'node_dead', id: n.id, name: n.name });
    });
  }

  _buildModel() {
    const model = new MLP(
      this.dataset.n_features,
      this.hidden,
      this.dataset.n_classes,
      0,
    );
    this.ps = new ParameterServer(model.vectorSize(), this.core);
    this.ps.params = model.toVector();
  }

  setDataset(dataset) {
    const spec = data.normalize(dataset);
    if (
      spec.id === this.dataset.id &&
      data.dumps(spec.params) === data.dumps(this.dataset.params)
    ) {
      return false;
    }
    const dimsChanged =
      spec.n_features !== this.dataset.n_features ||
      spec.n_classes !== this.dataset.n_classes;
    this.dataset = spec;
    if (dimsChanged) {
      this._roundDeltas.clear();
      this._buildModel();
    }
    return true;
  }

  // 把节点移出分组：先通知其退出，再从调度器摘除。
  async kick(nodeId) {
    await this.core.sendTo(nodeId, {
      type: MSG.BYE,
      flags: 0,
      requestId: 0,
      payload: Buffer.from('reason=kicked\n'),
    });
    await this.core.schedulerRemoveNode(nodeId);
    this._emit({ type: 'node_removed', id: nodeId });
    return true;
  }

  async clearNodes() {
    const nodes = await this.core.schedulerNodes();
    const ids = nodes.map((n) => n.id);
    for (const nid of ids) await this.kick(nid);
    return ids;
  }

  async nodes() {
    const list = await this.core.schedulerNodes();
    return list.map((n) => ({
      id: n.id,
      name: n.name,
      cores: n.cores,
      score: n.score,
      alive: n.alive,
    }));
  }

  _emit(ev) {
    try {
      this.onEvent(ev);
    } catch (err) {
      log.error('事件回调异常：%s', err.message);
    }
  }

  _onMessage(nodeId, msg) {
    if (msg.type !== MSG.GRAD_PUSH) return;
    try {
      const { meta, blob } = wire.unpack(msg.payload);
      const delta = wire.blobToVec(blob);
      let list = this._roundDeltas.get(meta.round);
      if (!list) {
        list = [];
        this._roundDeltas.set(meta.round, list);
      }
      list.push({ n: meta.n_samples, delta, meta });
      this.core.schedulerTaskDone(meta.task_id).catch(() => {});
    } catch (err) {
      log.error('解析 GRAD_PUSH 失败：%s', err.message);
    }
  }

  async waitWorkers(minWorkers, timeoutS = 1800) {
    const t0 = Date.now();
    let lastNote = 0;
    while ((Date.now() - t0) / 1000 < timeoutS) {
      const alive = await this.core.schedulerAliveCount();
      if (alive >= minWorkers) return true;
      if (this.stopFlag) return false;
      if (Date.now() - lastNote > 15000) {
        lastNote = Date.now();
        log.info('等待 Worker 入网（当前 %d / 需要 %d）…', alive, minWorkers);
      }
      await sleep(200);
    }
    return false;
  }

  async trainRound(
    kSteps,
    batch,
    lr,
    quorumRatio = 0.8,
    roundTimeoutS = 120,
  ) {
    const nodes = (await this.core.schedulerNodes()).filter((n) => n.alive);
    if (nodes.length === 0) return null;
    const roundId = this.ps.round + 1;
    const aliveIds = new Set(nodes.map((n) => n.id));

    const splitRaw = await this.core.schedulerWeightedSplit(this.dataset.size);
    const split = new Map();
    for (const [nid, size] of splitRaw) {
      if (aliveIds.has(nid)) split.set(nid, size);
    }
    if (split.size === 0) return null;

    const paramsBlob = wire.vecToBlob(this.ps.params);
    const ids = [...split.keys()].sort((a, b) => a - b);
    const assigned = new Map();

    for (const nid of ids) {
      const size = split.get(nid);
      let offset = 0;
      for (const k of ids) {
        if (k < nid) offset += split.get(k);
      }
      const taskId = await this.core.schedulerCreateTask();
      await this.core.schedulerAssignTask(taskId, nid);
      const payload = wire.pack(
        {
          task_id: taskId,
          round: roundId,
          shard_offset: offset,
          shard_len: size,
          k_steps: kSteps,
          batch,
          lr,
          dataset: this.dataset,
        },
        paramsBlob,
      );
      const ok = await this.core.sendTo(nid, {
        type: MSG.TASK_ASSIGN,
        flags: 0,
        requestId: 0,
        payload,
      });
      if (!ok) {
        await this.core.schedulerTaskFailed(taskId);
        log.warn('节点 %d 派发失败，任务回收', nid);
        continue;
      }
      assigned.set(nid, taskId);
    }
    if (assigned.size === 0) return null;

    const quorum = Math.max(1, Math.ceil(quorumRatio * assigned.size));
    this._roundDeltas.set(roundId, []);
    const deadline = Date.now() + roundTimeoutS * 1000;
    for (;;) {
      const got = (this._roundDeltas.get(roundId) || []).length;
      if (got >= quorum || got >= assigned.size) break;
      if (Date.now() >= deadline || this.stopFlag) {
        log.warn(
          'round=%d 超时：%d/%d 节点回报，按 quorum 聚合',
          roundId,
          got,
          assigned.size,
        );
        break;
      }
      await sleep(100);
    }

    const entries = this._roundDeltas.get(roundId) || [];
    this._roundDeltas.delete(roundId);
    if (entries.length === 0) {
      log.warn('round=%d 无任何回报，跳过', roundId);
      return null;
    }

    await this.ps.aggregate(entries);

    // 评估（固定留出集：数据集前 1000 条）
    const ds = data.make(this.dataset);
    const d = this.dataset.n_features;
    const take = Math.min(1000, ds.y.length);
    const Xe = ds.X.subarray(0, take * d);
    const ye = ds.y.subarray(0, take);
    const model = new MLP(d, this.hidden, this.dataset.n_classes, 0);
    model.loadVector(this.ps.params);
    const acc = model.accuracy(Xe, ye);
    const loss = model.lossAndGrads(Xe, ye).loss;

    const stat = {
      type: 'round',
      round: this.ps.round,
      workers: entries.length,
      eval_loss: round4(loss),
      eval_acc: round4(acc),
      alive: await this.core.schedulerAliveCount(),
    };
    log.info(
      'round=%d workers=%d eval_loss=%.4f eval_acc=%.4f',
      stat.round,
      stat.workers,
      stat.eval_loss,
      stat.eval_acc,
    );
    this._emit(stat);
    return stat;
  }

  async train({
    rounds,
    kSteps,
    batch,
    lr,
    minWorkers = 1,
    ckptPath = null,
    ckptEvery = 5,
    dataset = null,
    waitTimeoutS = 300,
  }) {
    this.stopFlag = false;
    if (dataset !== null && dataset !== undefined && this.setDataset(dataset)) {
      log.info(
        '数据集：%s（%d 类 · %d 样本）',
        this.dataset.name,
        this.dataset.n_classes,
        this.dataset.size,
      );
    }
    log.info('等待 worker 入网（≥%d，最多 %.0fs）…', minWorkers, waitTimeoutS);
    if (!(await this.waitWorkers(minWorkers, waitTimeoutS))) {
      log.error('无 worker 入网，退出本轮训练');
      this._emit({
        type: 'train_end',
        round: this.ps.round,
        reason: 'no_worker',
      });
      return;
    }
    await sleep(1000); // 等 worker 装好消息处理器，避免首轮任务被丢弃
    this._emit({
      type: 'train_start',
      rounds,
      dataset: this.dataset.name,
    });
    for (let i = 0; i < rounds; i++) {
      if (this.stopFlag) break;
      const stat = await this.trainRound(kSteps, batch, lr);
      if (stat === null) {
        await sleep(500);
        continue;
      }
      if (ckptPath && stat.round % ckptEvery === 0) {
        saveCheckpoint(ckptPath, this.ps.params, this.ps.round);
        log.info('检查点已保存：%s (round=%d)', ckptPath, this.ps.round);
      }
    }
    if (ckptPath) {
      saveCheckpoint(ckptPath, this.ps.params, this.ps.round);
      log.info('检查点已保存：%s (round=%d)', ckptPath, this.ps.round);
    }
    this._emit({ type: 'train_end', round: this.ps.round });
  }
}

module.exports = { MasterNode, ParameterServer };
