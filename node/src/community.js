'use strict';

// 社区数据集目录（可配置数据源）。
// 当配置了社区地址后，会尝试从 <base>/catalog.json 拉取目录并合并到内置列表；
// 拉取失败时静默回退，不影响离线使用。

const data = require('./data');
const { createLogger } = require('./logger');

const log = createLogger('mahe.community');
const CATALOG_TIMEOUT = 4000;

function communityUrl() {
  return (process.env.MAHE_COMMUNITY_URL || '').trim().replace(/\/+$/, '');
}

function validate(raw) {
  if (!raw || typeof raw !== 'object') return null;
  let spec;
  try {
    spec = data.normalize(raw);
  } catch {
    return null;
  }
  spec.source = 'community';
  if (!String(spec.id || '').startsWith('community:')) {
    spec.id = `community:${spec.id || spec.name}`;
    spec.name = raw.name || spec.id;
  }
  if (raw.author) spec.author = String(raw.author);
  return spec;
}

async function fetchCatalog(url, timeout = CATALOG_TIMEOUT) {
  const base = (url || communityUrl()).replace(/\/+$/, '');
  if (!base) return [];
  const target = base.endsWith('.json') ? base : `${base}/catalog.json`;
  let payload;
  try {
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), timeout);
    try {
      const resp = await fetch(target, { signal: controller.signal });
      if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
      payload = await resp.json();
    } finally {
      clearTimeout(timer);
    }
  } catch (err) {
    log.info('社区目录不可用（%s）：%s', target, err.message);
    return [];
  }

  const items = Array.isArray(payload) ? payload : payload && payload.datasets;
  if (!Array.isArray(items)) return [];
  const out = [];
  for (const raw of items) {
    const spec = validate(raw);
    if (spec) out.push(spec);
  }
  return out;
}

async function catalog(url) {
  const base = url !== undefined && url !== null ? url : communityUrl();
  const datasets = data.listBuiltin();
  const seen = new Set(datasets.map((d) => d.id));
  const remote = base ? await fetchCatalog(base) : [];
  for (const spec of remote) {
    if (!seen.has(spec.id)) {
      datasets.push(spec);
      seen.add(spec.id);
    }
  }
  return {
    datasets,
    community: {
      configured: Boolean(base),
      url: base || '',
      count: remote.length,
    },
  };
}

module.exports = { communityUrl, validate, fetchCatalog, catalog, CATALOG_TIMEOUT };
