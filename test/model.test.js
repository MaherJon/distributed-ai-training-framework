'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { MLP } = require('../node/src/model');
const data = require('../node/src/data');

test('MLP 参数向量序列化与还原', () => {
  const m = new MLP(2, 8, 3, 0);
  assert.equal(m.vectorSize(), 2 * 8 + 8 + 8 * 3 + 3);
  const vec = m.toVector();
  const m2 = new MLP(2, 8, 3, 1);
  m2.loadVector(vec);
  assert.deepEqual(Array.from(m2.toVector()), Array.from(vec));
  assert.throws(() => m2.loadVector(new Float32Array(3)), /size mismatch/);
});

test('MLP 在高斯团数据集上可以收敛', () => {
  const spec = data.normalize('builtin:gauss3');
  const ds = data.make({ ...spec, size: 3000 });
  const model = new MLP(spec.n_features, 16, spec.n_classes, 0);
  const d = spec.n_features;
  const trainN = 1500;
  const X = ds.X.subarray(0, trainN * d);
  const y = ds.y.subarray(0, trainN);
  let firstLoss = 0;
  for (let step = 0; step < 60; step++) {
    const { loss, grads } = model.lossAndGrads(X, y);
    if (step === 0) firstLoss = loss;
    for (let k = 0; k < model.vec.length; k++) {
      model.vec[k] -= 0.5 * grads[k];
    }
  }
  const Xe = ds.X.subarray(trainN * d, 3000 * d);
  const ye = ds.y.subarray(trainN, 3000);
  const acc = model.accuracy(Xe, ye);
  assert.ok(firstLoss > 0.5, `first loss=${firstLoss}`);
  assert.ok(acc > 0.9, `eval acc=${acc}`);
});
