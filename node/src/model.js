'use strict';

// 纯 JS MLP（CPU-only 节点的参考训练后端）。
// 模型：X → Linear(d,h) → tanh → Linear(h,c) → softmax，交叉熵损失。
// 参数以一维 float32 向量存取（便于 C++ 内核聚合与网络传输）。

const { createRng } = require('./rng');

class MLP {
  constructor(dIn, dHidden, nClasses, seed = 0) {
    this.dIn = dIn;
    this.dHidden = dHidden;
    this.nClasses = nClasses;
    this.shapes = [
      ['W1', dIn * dHidden],
      ['b1', dHidden],
      ['W2', dHidden * nClasses],
      ['b2', nClasses],
    ];
    this.vec = new Float32Array(this.vectorSize());
    const rng = createRng(seed);
    const scale1 = Math.sqrt(2.0 / dIn);
    const scale2 = Math.sqrt(2.0 / dHidden);
    const w1 = this._slice('W1');
    const w2 = this._slice('W2');
    for (let i = 0; i < w1.length; i++) w1[i] = rng.normal() * scale1;
    for (let i = 0; i < w2.length; i++) w2[i] = rng.normal() * scale2;
    // b1 / b2 已初始化为 0
  }

  vectorSize() {
    let total = 0;
    for (const [, size] of this.shapes) total += size;
    return total;
  }

  _slice(name) {
    let pos = 0;
    for (const [key, size] of this.shapes) {
      if (key === name) return this.vec.subarray(pos, pos + size);
      pos += size;
    }
    throw new Error(`unknown param: ${name}`);
  }

  toVector() {
    return new Float32Array(this.vec);
  }

  loadVector(vec) {
    if (vec.length !== this.vec.length) {
      throw new Error(`param vector size mismatch: ${this.vec.length} != ${vec.length}`);
    }
    this.vec.set(vec);
  }

  forward(X, n) {
    const d = this.dIn;
    const h = this.dHidden;
    const C = this.nClasses;
    const W1 = this._slice('W1');
    const b1 = this._slice('b1');
    const W2 = this._slice('W2');
    const b2 = this._slice('b2');
    const count = n === undefined ? Math.floor(X.length / d) : n;
    const probs = new Float32Array(count * C);
    const a1 = new Float32Array(h);
    const logits = new Float32Array(C);
    for (let s = 0; s < count; s++) {
      const xoff = s * d;
      for (let j = 0; j < h; j++) {
        let z = b1[j];
        for (let i = 0; i < d; i++) z += X[xoff + i] * W1[i * h + j];
        a1[j] = Math.tanh(z);
      }
      let maxLogit = -Infinity;
      for (let c = 0; c < C; c++) {
        let z = b2[c];
        for (let j = 0; j < h; j++) z += a1[j] * W2[j * C + c];
        logits[c] = z;
        if (z > maxLogit) maxLogit = z;
      }
      let sum = 0;
      for (let c = 0; c < C; c++) {
        const e = Math.exp(logits[c] - maxLogit);
        probs[s * C + c] = e;
        sum += e;
      }
      for (let c = 0; c < C; c++) probs[s * C + c] /= sum;
    }
    return probs;
  }

  lossAndGrads(X, y) {
    const d = this.dIn;
    const h = this.dHidden;
    const C = this.nClasses;
    const n = y.length;
    const W1 = this._slice('W1');
    const b1 = this._slice('b1');
    const W2 = this._slice('W2');
    const b2 = this._slice('b2');
    const grads = new Float32Array(this.vec.length);
    const gW1 = grads.subarray(0, d * h);
    const gb1 = grads.subarray(d * h, d * h + h);
    const gW2 = grads.subarray(d * h + h, d * h + h + h * C);
    const gb2 = grads.subarray(d * h + h + h * C);
    const a1 = new Float32Array(h);
    const logits = new Float32Array(C);
    const probs = new Float32Array(C);
    const dlogits = new Float32Array(C);
    let loss = 0;

    for (let s = 0; s < n; s++) {
      const xoff = s * d;
      for (let j = 0; j < h; j++) {
        let z = b1[j];
        for (let i = 0; i < d; i++) z += X[xoff + i] * W1[i * h + j];
        a1[j] = Math.tanh(z);
      }
      let maxLogit = -Infinity;
      for (let c = 0; c < C; c++) {
        let z = b2[c];
        for (let j = 0; j < h; j++) z += a1[j] * W2[j * C + c];
        logits[c] = z;
        if (z > maxLogit) maxLogit = z;
      }
      let sum = 0;
      for (let c = 0; c < C; c++) {
        probs[c] = Math.exp(logits[c] - maxLogit);
        sum += probs[c];
      }
      for (let c = 0; c < C; c++) probs[c] /= sum;
      const label = y[s];
      loss += -Math.log(probs[label] + 1e-12);
      for (let c = 0; c < C; c++) dlogits[c] = probs[c] - (c === label ? 1 : 0);

      for (let c = 0; c < C; c++) {
        const dl = dlogits[c];
        gb2[c] += dl;
        for (let j = 0; j < h; j++) gW2[j * C + c] += a1[j] * dl;
      }
      for (let j = 0; j < h; j++) {
        let da = 0;
        for (let c = 0; c < C; c++) da += dlogits[c] * W2[j * C + c];
        const dz = da * (1 - a1[j] * a1[j]);
        gb1[j] += dz;
        for (let i = 0; i < d; i++) gW1[i * h + j] += X[xoff + i] * dz;
      }
    }
    const inv = n > 0 ? 1 / n : 0;
    for (let i = 0; i < grads.length; i++) grads[i] *= inv;
    return { loss: n > 0 ? loss / n : 0, grads };
  }

  accuracy(X, y) {
    const d = this.dIn;
    const C = this.nClasses;
    const n = y.length;
    if (n === 0) return 0;
    const probs = this.forward(X, n);
    let hit = 0;
    for (let s = 0; s < n; s++) {
      let best = 0;
      let bestP = -Infinity;
      for (let c = 0; c < C; c++) {
        const p = probs[s * C + c];
        if (p > bestP) {
          bestP = p;
          best = c;
        }
      }
      if (best === y[s]) hit++;
    }
    return hit / n;
  }
}

module.exports = { MLP };
