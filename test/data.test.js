'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const data = require('../node/src/data');

test('内置数据集可确定性重建', () => {
  for (const id of ['builtin:spiral3', 'builtin:gauss3', 'builtin:rings4']) {
    const spec = data.normalize(id);
    const a = data.make({ ...spec, size: 600 });
    const b = data.make({ ...spec, size: 600 });
    assert.equal(a.X.length, 600 * spec.n_features);
    assert.equal(a.y.length, 600);
    assert.deepEqual(Array.from(a.X), Array.from(b.X));
    assert.deepEqual(Array.from(a.y), Array.from(b.y));
    const classes = new Set(Array.from(a.y));
    assert.equal(classes.size, spec.n_classes);
  }
});

test('normalize 拒绝未知 id 与未知生成器', () => {
  assert.throws(() => data.normalize('builtin:does-not-exist'), /未知数据集/);
  assert.throws(
    () => data.normalize({ generator: 'evil', n_features: 2, n_classes: 2, size: 10 }),
    /不支持的数据集生成器/,
  );
  const spec = data.normalize({
    id: 'community:custom',
    generator: 'gauss3',
    n_features: 2,
    n_classes: 3,
    size: 120,
    seed: 7,
  });
  assert.equal(spec.generator, 'gauss3');
  assert.equal(spec.size, 120);
});

test('estimate 返回训练量口径', () => {
  const est = data.estimate('builtin:spiral3', 20, 20, 64, 2);
  assert.equal(est.steps_total, 400);
  assert.equal(est.steps_per_worker, 20);
  assert.equal(est.samples_per_round, 2560);
  assert.equal(est.epochs, 8.53);
  assert.equal(est.verdict, '训练量适中');
  assert.equal(data.estimate('builtin:spiral3', 1, 1, 1, 1).verdict.includes('偏少'), true);
});

test('shard 按特征维度切片', () => {
  const spec = data.normalize('builtin:gauss3');
  const ds = data.make({ ...spec, size: 60 });
  const sh = data.shard(ds.X, ds.y, 10, 20, spec.n_features);
  assert.equal(sh.y.length, 20);
  assert.equal(sh.X.length, 20 * spec.n_features);
  assert.equal(sh.y[0], ds.y[10]);
  assert.equal(sh.X[0], ds.X[10 * spec.n_features]);
});
