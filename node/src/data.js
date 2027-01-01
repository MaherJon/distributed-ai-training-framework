'use strict';

// 数据集注册表：内置可复现数据集 + 统一的数据集描述符。
// 所有节点用同一份描述符（spec）在本地生成同一数据集，再按 offset/length
// 取分片——避免在网络上传输训练数据本身。

const { createRng } = require('./rng');

const N_FEATURES = 2;
const N_CLASSES = 3;
const DATASET_SIZE = 6000;
const DATA_SEED = 20261108;
const DEFAULT_DATASET_ID = 'builtin:spiral3';

function _emptyDataset(size, nFeatures, nClasses) {
  return {
    X: new Float32Array(size * nFeatures),
    y: new Int32Array(size),
    nFeatures,
    nClasses,
  };
}

function _spiral3(spec) {
  const n = Number(spec.size);
  const noise = Number((spec.params || {}).noise ?? 0.3);
  const classes = Number(spec.n_classes);
  const d = Number(spec.n_features);
  const rng = createRng(Number(spec.seed));
  const per = Math.max(1, Math.floor(n / classes));
  const total = per * classes;
  const ds = _emptyDataset(total, d, classes);
  let pos = 0;
  for (let c = 0; c < classes; c++) {
    const angle = (c * 2 * Math.PI) / Math.max(1, classes);
    const cosA = Math.cos(angle);
    const sinA = Math.sin(angle);
    for (let k = 0; k < per; k++) {
      const t = rng.uniform(0, Math.PI);
      const r = 1.0 + noise * rng.normal();
      const bx = r * Math.cos(t);
      const by = r * Math.sin(t) * 0.6 + 0.5 * t;
      ds.X[pos * d] = bx * cosA - by * sinA;
      ds.X[pos * d + 1] = bx * sinA + by * cosA;
      ds.y[pos] = c;
      pos++;
    }
  }
  return _shuffle(ds, rng);
}

function _gauss3(spec) {
  const n = Number(spec.size);
  const spread = Number((spec.params || {}).spread ?? 0.6);
  const classes = Number(spec.n_classes);
  const d = Number(spec.n_features);
  const rng = createRng(Number(spec.seed));
  const per = Math.max(1, Math.floor(n / classes));
  const total = per * classes;
  const ds = _emptyDataset(total, d, classes);
  let pos = 0;
  for (let c = 0; c < classes; c++) {
    const angle = (2 * Math.PI * c) / Math.max(1, classes);
    const cx = 2.2 * Math.cos(angle);
    const cy = 2.2 * Math.sin(angle);
    for (let k = 0; k < per; k++) {
      ds.X[pos * d] = cx + spread * rng.normal();
      ds.X[pos * d + 1] = cy + spread * rng.normal();
      ds.y[pos] = c;
      pos++;
    }
  }
  return _shuffle(ds, rng);
}

function _rings4(spec) {
  const n = Number(spec.size);
  const noise = Number((spec.params || {}).noise ?? 0.12);
  const classes = Number(spec.n_classes);
  const d = Number(spec.n_features);
  const rng = createRng(Number(spec.seed));
  const per = Math.max(1, Math.floor(n / classes));
  const total = per * classes;
  const ds = _emptyDataset(total, d, classes);
  let pos = 0;
  for (let c = 0; c < classes; c++) {
    const radius = 1.0 + 0.9 * c;
    for (let k = 0; k < per; k++) {
      const theta = rng.uniform(0, 2 * Math.PI);
      const r = radius + noise * rng.normal();
      ds.X[pos * d] = r * Math.cos(theta);
      ds.X[pos * d + 1] = r * Math.sin(theta);
      ds.y[pos] = c;
      pos++;
    }
  }
  return _shuffle(ds, rng);
}

function _shuffle(ds, rng) {
  const d = ds.nFeatures;
  const total = ds.y.length;
  const idx = rng.permutation(total);
  const X = new Float32Array(total * d);
  const y = new Int32Array(total);
  for (let i = 0; i < total; i++) {
    const src = idx[i];
    for (let j = 0; j < d; j++) X[i * d + j] = ds.X[src * d + j];
    y[i] = ds.y[src];
  }
  ds.X = X;
  ds.y = y;
  return ds;
}

const GENERATORS = {
  spiral3: _spiral3,
  gauss3: _gauss3,
  rings4: _rings4,
};

const BUILTIN_DATASETS = [
  {
    id: 'builtin:spiral3',
    name: '三簇螺旋',
    generator: 'spiral3',
    n_features: 2,
    n_classes: 3,
    size: DATASET_SIZE,
    seed: DATA_SEED,
    params: { noise: 0.3 },
    source: 'builtin',
    description: '入门首选：非线性可分，观察 loss 下降最直观。',
    recommended: { rounds: 20, k_steps: 20, batch: 64 },
  },
  {
    id: 'builtin:gauss3',
    name: '高斯团（三类）',
    generator: 'gauss3',
    n_features: 2,
    n_classes: 3,
    size: 6000,
    seed: 20261109,
    params: { spread: 0.6 },
    source: 'builtin',
    description: '最简数据：先确认集群与训练链路是否正常。',
    recommended: { rounds: 10, k_steps: 10, batch: 64 },
  },
  {
    id: 'builtin:rings4',
    name: '同心环（四类）',
    generator: 'rings4',
    n_features: 2,
    n_classes: 4,
    size: 8000,
    seed: 20261110,
    params: { noise: 0.12 },
    source: 'builtin',
    description: '稍难：四类非线性边界，适合观察更多轮次的效果。',
    recommended: { rounds: 30, k_steps: 20, batch: 64 },
  },
];

const _BY_ID = new Map(BUILTIN_DATASETS.map((d) => [d.id, d]));

function _clone(spec) {
  return JSON.parse(JSON.stringify(spec));
}

function listBuiltin() {
  return BUILTIN_DATASETS.map(_clone);
}

function get(datasetId) {
  const spec = _BY_ID.get(datasetId);
  return spec ? _clone(spec) : null;
}

function defaultSpec() {
  return _clone(_BY_ID.get(DEFAULT_DATASET_ID));
}

function normalize(spec) {
  if (spec === undefined || spec === null || spec === '') return defaultSpec();
  if (typeof spec === 'string') {
    const found = get(spec);
    if (!found) throw new Error(`未知数据集：${spec}`);
    return found;
  }
  if (typeof spec !== 'object') throw new Error('数据集描述符必须是对象或 id');

  const base = get(String(spec.id || '')) || defaultSpec();
  const merged = {
    ...base,
    ...spec,
    params: { ...(base.params || {}), ...(spec.params || {}) },
    recommended: { ...(base.recommended || {}), ...(spec.recommended || {}) },
  };
  const generator = String(merged.generator || '');
  if (!GENERATORS[generator]) {
    throw new Error(`不支持的数据集生成器：${generator || '未指定'}`);
  }
  merged.n_features = Number(merged.n_features) || N_FEATURES;
  merged.n_classes = Number(merged.n_classes) || N_CLASSES;
  merged.size = Math.max(1, Number(merged.size) || DATASET_SIZE);
  merged.seed = Number(merged.seed) || DATA_SEED;
  if (!merged.name) merged.name = merged.id || '未命名数据集';
  return merged;
}

// 按描述符确定性生成数据集；n 仅用于临时缩放（评估/调试）。
function make(spec, n) {
  let resolved = normalize(spec);
  if (n !== undefined && n !== null && Number(n) !== resolved.size) {
    resolved = { ...resolved, size: Number(n) };
  }
  return GENERATORS[resolved.generator](resolved);
}

// 兼容旧接口：默认三簇螺旋。
function makeDataset(n = DATASET_SIZE, seed = DATA_SEED) {
  const spec = { ...defaultSpec(), size: Number(n), seed: Number(seed) };
  return GENERATORS[spec.generator](spec);
}

function shard(X, y, offset, length, nFeatures) {
  const d = nFeatures || (y.length ? Math.round(X.length / y.length) : 2);
  const start = Math.max(0, offset);
  const end = Math.min(y.length, offset + length);
  return {
    X: X.subarray(start * d, end * d),
    y: y.subarray(start, end),
  };
}

function estimate(spec, rounds, kSteps, batch, workers = 1) {
  const resolved = normalize(spec);
  const size = Number(resolved.size);
  workers = Math.max(1, Math.floor(Number(workers) || 1));
  rounds = Math.max(1, Math.floor(Number(rounds) || 1));
  kSteps = Math.max(1, Math.floor(Number(kSteps) || 1));
  batch = Math.max(1, Math.floor(Number(batch) || 1));

  const steps = rounds * kSteps;
  const samplesPerWorker = size / workers;
  const perRoundSamples = Math.min(size, kSteps * batch * workers);
  const epochs = (rounds * perRoundSamples) / size;
  return {
    dataset_size: size,
    workers,
    steps_total: steps,
    steps_per_worker: kSteps,
    samples_per_worker: Math.floor(samplesPerWorker),
    samples_per_round: Math.floor(Math.min(size, perRoundSamples)),
    epochs: Math.round(epochs * 100) / 100,
    verdict: verdict(epochs),
  };
}

function verdict(epochs) {
  if (epochs < 1) return '训练量偏少：模型可能还没开始收敛';
  if (epochs > 200) return '训练量偏大：小数据集上容易过拟合';
  if (epochs > 50) return '训练量充足：注意观察验证集指标是否继续提升';
  return '训练量适中';
}

function dumps(spec) {
  return JSON.stringify(spec);
}

module.exports = {
  N_FEATURES,
  N_CLASSES,
  DATASET_SIZE,
  DATA_SEED,
  DEFAULT_DATASET_ID,
  BUILTIN_DATASETS,
  GENERATORS,
  listBuiltin,
  get,
  defaultSpec,
  normalize,
  make,
  makeDataset,
  shard,
  estimate,
  verdict,
  dumps,
};
