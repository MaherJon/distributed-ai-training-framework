'use strict';

// 自动发现并部署合格子端：扫描局域网 → 选出开放 SSH 的候选设备 →
// 并发执行“拉取源码 + node build.js + 后台启动 Worker”。
// 不猜测密码：SSH 使用 BatchMode，只有已配置免密登录（密钥/agent）的设备会成功。

const lanScan = require('./lan_scan');
const deployer = require('./deployer');

const DEFAULT_CONCURRENCY = 3;

// 符合“可自动安装训练后端”的设备：SSH 通道可用且尚未运行 MAHE。
function selectDeployTargets(devices, { includeMahe = false } = {}) {
  return (devices || []).filter((d) => {
    if (!d || d.channel !== 'ssh' || !d.deployable) return false;
    if (d.mahe && !includeMahe) return false;
    return true;
  });
}

async function deployAll(targets, opts, { deploy, onLog, concurrency = DEFAULT_CONCURRENCY } = {}) {
  const log = onLog || (() => {});
  const deployFn = deploy || deployer.runSshDeploy;
  const cfg = opts.deployConfig || new deployer.DeployConfig();
  const results = new Array(targets.length);
  let next = 0;

  const worker = async () => {
    for (;;) {
      const i = next++;
      if (i >= targets.length) return;
      const dev = targets[i];
      log(`[AUTO] 安装训练后端：${dev.name}（${dev.ip}）…`);
      let rc = -1;
      let error = '';
      try {
        rc = await deployFn(dev.ip, cfg, {
          user: opts.user || '',
          keyPath: opts.key || null,
          onLog: (text) => log(`[${dev.ip}] ${text}`),
        });
      } catch (err) {
        error = err.message;
        log(`[AUTO] ${dev.ip} 部署失败：${err.message}`);
      }
      results[i] = {
        ip: dev.ip,
        name: dev.name,
        ok: rc === 0,
        code: rc,
        error,
      };
      if (rc === 0) {
        log(`[AUTO] ${dev.name}（${dev.ip}）训练后端已安装并启动`);
      } else {
        log(`[AUTO] ${dev.name}（${dev.ip}）部署未成功（code=${rc}）`);
      }
    }
  };

  const count = Math.min(Math.max(1, concurrency), targets.length);
  await Promise.all(Array.from({ length: count }, () => worker()));
  return results;
}

async function autoDeployWorkers(
  opts = {},
  { onLog, scan, deploy, deployConfig, concurrency = DEFAULT_CONCURRENCY } = {},
) {
  const log = onLog || (() => {});
  const scanFn = scan || lanScan.scanDevices;

  log('[AUTO] 正在自动检测局域网内符合要求的设备…');
  let devices;
  try {
    devices = await scanFn({
      subnet: opts.subnet || undefined,
      onLog: (kind, text) => log(`[${kind}] ${text}`),
    });
  } catch (err) {
    log(`[AUTO] 扫描失败：${err.message}`);
    return { devices: [], targets: [], results: [], deployed: 0 };
  }

  const targets = selectDeployTargets(devices);
  const runningMahe = devices.filter((d) => d.mahe).length;
  const candidates = devices.filter((d) => d.candidate).length;
  log(
    `[AUTO] 扫描完成：在线候选 ${candidates} 台，其中可自动部署 ${targets.length} 台` +
      `${runningMahe ? `，已运行 MAHE ${runningMahe} 台` : ''}`,
  );

  if (!targets.length) {
    return { devices, targets, results: [], deployed: 0 };
  }

  for (const t of targets) {
    log(
      `[AUTO] 合格设备：${t.name}（${t.type}）· ${t.ip} · ${t.vendor || '厂商未知'} · ${t.note}`,
    );
  }

  const results = await deployAll(
    targets,
    { ...opts, deployConfig },
    { deploy, onLog: log, concurrency },
  );
  const deployed = results.filter((r) => r.ok).length;
  log(`[AUTO] 自动部署完成：成功 ${deployed}/${targets.length} 台`);
  return { devices, targets, results, deployed };
}

module.exports = {
  DEFAULT_CONCURRENCY,
  selectDeployTargets,
  deployAll,
  autoDeployWorkers,
};
