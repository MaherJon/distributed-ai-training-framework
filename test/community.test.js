'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const community = require('../node/src/community');

test('validate 接受合法描述符并加 community 前缀', () => {
  const spec = community.validate({
    id: 'my-set',
    name: '我的数据集',
    generator: 'gauss3',
    n_features: 2,
    n_classes: 3,
    size: 300,
    seed: 1,
    author: 'alice',
  });
  assert.ok(spec);
  assert.equal(spec.id, 'community:my-set');
  assert.equal(spec.source, 'community');
  assert.equal(spec.author, 'alice');
});

test('validate 跳过未知生成器与非法条目', () => {
  assert.equal(community.validate(null), null);
  assert.equal(community.validate({ generator: 'evil', size: 10 }), null);
});

test('catalog 无社区地址时返回内置目录', async () => {
  const info = await community.catalog('');
  assert.equal(info.community.configured, false);
  assert.ok(info.datasets.length >= 3);
  assert.ok(info.datasets.some((d) => d.id === 'builtin:spiral3'));
});
