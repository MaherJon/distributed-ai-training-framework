'use strict';

// MAHE 命令行控制台：替代原 Web 终端。
// 默认进入交互式控制台：先显示启动字幕（UI 就绪），再初始化 C++ 核心与训练模块；
// 也支持 train / worker / scan / deploy / datasets / ask 等子命令。

const fs = require('node:fs');
const path = require('node:path');
const readline = require('node:readline');
const { spawn } = require('node:child_process');

const data = require('./data');
const community = require('./community');
const lanScan = require('./lan_scan');
const deployer = require('./deployer');
const agent = require('./agent');
const logger = require('./logger');
const autoDeploy = require('./auto_deploy');
const { CoreBridge } = require('./bridge');
const { MasterNode } = require('./master');
const { WorkerNode, microBenchmark } = require('./worker');

const VERSION = require('../../package.json').version;
const DEFAULT_TOKEN = 'mahe-demo-token';
const TCP_PORT = 47820;
const UDP_PORT = 47821;
const DEFAULT_JOIN_TIMEOUT = 60;

const LIMITS = {
  rounds: [1, 2000],
  k_steps: [1, 20000],
  batch: [1, 8192],
  lr: [1e-4, 10.0],
  min_workers: [1, 128],
};

const VALUE_OPTS = new Set([
  'role', 'master', 'master-port', 'name', 'cluster-name', 'token',
  'tcp-port', 'udp-port', 'advertise-host', 'subnet', 'repo', 'branch',
  'community', 'dataset', 'rounds', 'k-steps', 'batch', 'lr', 'hidden',
  'min-workers', 'wait-timeout', 'join-timeout', 'ckpt', 'user', 'key',
  'host', 'script', 'output', 'text',
]);

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function intOpt(value, def) {
  if (value === undefined || value === null || value === true) return def;
  const n = parseInt(value, 10);
  return Number.isFinite(n) ? n : def;
}

function floatOpt(value, def) {
  if (value === undefined || value === null || value === true) return def;
  const n = Number(value);
  return Number.isFinite(n) ? n : def;
}

function parseArgs(argv) {
  const opts = { _: [] };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '-t') {
      opts.test = true;
      continue;
    }
    if (a === '-v') {
      opts.version = true;
      continue;
    }
    if (a === '-h') {
      opts.help = true;
      continue;
    }
    if (a === '--no-asm') {
      opts['no-asm'] = true;
      continue;
    }
    if (a.startsWith('--')) {
      const eq = a.indexOf('=');
      let key;
      let val;
      if (eq >= 0) {
        key = a.slice(2, eq);
        val = a.slice(eq + 1);
      } else {
        key = a.slice(2);
        if (VALUE_OPTS.has(key)) {
          if (i + 1 >= argv.length) {
            throw new Error(`选项 --${key} 缺少参数值`);
          }
          val = argv[++i];
        } else {
          val = true;
        }
      }
      opts[key] = val;
      continue;
    }
    if (a.startsWith('-') && a.length > 1) {
      opts[a.slice(1)] = true;
      continue;
    }
    opts._.push(a);
  }
  return opts;
}

function defaultModelPath() {
  return path.join(process.cwd(), 'checkpoints', 'mahe_model.npz');
}

function baseSettings(opts) {
  const spec = data.normalize(opts.dataset || undefined);
  return {
    dataset: spec.id,
    dataset_name: spec.name,
    model_path: opts.ckpt || defaultModelPath(),
    rounds: intOpt(opts.rounds, 20),
    k_steps: intOpt(opts['k-steps'], 20),
    batch: intOpt(opts.batch, 64),
    lr: floatOpt(opts.lr, 0.5),
    min_workers: intOpt(opts['min-workers'], 1),
    hidden: intOpt(opts.hidden, 32),
  };
}

function validateSettings(settings) {
  for (const [key, [lo, hi]] of Object.entries(LIMITS)) {
    const value = settings[key];
    if (typeof value !== 'number' || !Number.isFinite(value) || value < lo || value > hi) {
      return `${key} 需在 ${lo} ~ ${hi} 之间`;
    }
  }
  try {
    data.normalize(settings.dataset);
  } catch (err) {
    return `数据集无效：${err.message}`;
  }
  if (!String(settings.model_path || '').trim()) return '模型保存路径不能为空';
  return '';
}

function masterHostFor(opts) {
  if (opts['advertise-host']) return String(opts['advertise-host']);
  const ips = lanScan.localIpv4Addresses();
  return ips[0] || '127.0.0.1';
}

function deployConfigFor(opts) {
  return new deployer.DeployConfig({
    repo: deployer.repoUrl(opts.repo || undefined),
    branch: deployer.branchName(opts.branch || undefined),
    master_host: masterHostFor(opts),
    master_port: intOpt(opts['tcp-port'], TCP_PORT),
    token: opts.token || DEFAULT_TOKEN,
    hidden: intOpt(opts.hidden, 32),
  });
}

// 默认开启自动发现并部署合格设备；--test 自测与 --no-auto-deploy 除外。
function autoDeployEnabled(opts) {
  if (opts['no-auto-deploy']) return false;
  if (opts['auto-deploy']) return true;
  return !opts.test;
}

// 轮询在线 Worker 数，直到达到 expected 或超时；返回最终在线数。
async function waitForAlive(core, expected, timeoutMs, onTick) {
  const deadline = Date.now() + timeoutMs;
  let alive = await core.schedulerAliveCount();
  let last = -1;
  for (;;) {
    if (onTick && alive !== last) {
      last = alive;
      onTick(alive, expected);
    }
    if (alive >= expected || Date.now() >= deadline) return alive;
    await sleep(500);
    alive = await core.schedulerAliveCount();
  }
}

async function startMasterCore(opts, info) {
  const bridge = new CoreBridge();
  info('INIT', '初始化 C++ 核心（传输 / 发现 / 调度 / SIMD）…');
  const tcpPort = intOpt(opts['tcp-port'], TCP_PORT);
  const udpPort = intOpt(opts['udp-port'], UDP_PORT);
  const ok = await bridge.startMaster({
    clusterName: opts['cluster-name'] || 'mahe-demo',
    token: opts.token || DEFAULT_TOKEN,
    tcpPort,
    udpPort,
    enableBeacon: true,
    heartbeatTimeoutMs: 10000,
  });
  if (!ok) {
    await bridge.close();
    throw new Error(`训练核心启动失败：TCP ${tcpPort} 可能被占用`);
  }
  info('INIT', `传输层就绪：TCP ${tcpPort} / UDP ${udpPort}`);
  const impl = await bridge.kernelImpl();
  info('INIT', `计算内核：${impl}`);
  return bridge;
}

function spawnDemoWorkers(opts, onLine) {
  const bin = path.join(__dirname, '..', 'bin', 'mahe.js');
  const sink = onLine || ((line) => process.stderr.write(line + '\n'));
  const workers = [];
  for (let i = 0; i < 2; i++) {
    const args = [
      bin, 'worker',
      '--master', '127.0.0.1',
      '--master-port', String(intOpt(opts['tcp-port'], TCP_PORT)),
      '--token', opts.token || DEFAULT_TOKEN,
      '--name', `demo-w${i}`,
      '--hidden', String(intOpt(opts.hidden, 32)),
    ];
    const child = spawn(process.execPath, args, {
      stdio: ['ignore', 'ignore', 'pipe'],
      windowsHide: true,
    });
    let buf = '';
    child.stderr.on('data', (chunk) => {
      buf += chunk.toString('utf8');
      let idx;
      while ((idx = buf.indexOf('\n')) >= 0) {
        const line = buf.slice(0, idx).replace(/\r$/, '');
        buf = buf.slice(idx + 1);
        if (line) sink(line);
      }
    });
    child.on('error', () => {});
    workers.push(child);
  }
  return workers;
}

function killWorkers(workers) {
  for (const w of workers) {
    try {
      w.kill();
    } catch {
      // 忽略
    }
  }
}

function pad(text, width) {
  const s = String(text === undefined || text === null ? '' : text);
  return s.length >= width ? s.slice(0, width) : s + ' '.repeat(width - s.length);
}

function formatDeviceTable(devices) {
  const lines = [];
  lines.push('序号  主机名 / 类型                 IP              厂商        MAC                通道    说明');
  lines.push('────  ────────────────────────────  ───────────────  ──────────  ─────────────────  ──────  ────────────');
  devices.forEach((d, i) => {
    lines.push(
      `${String(i + 1).padStart(2)}    ${pad(`${d.name} / ${d.type}`, 28)}  ${pad(d.ip, 15)}  ${pad(d.vendor || '未知', 10)}  ${pad(d.mac || '-', 17)}  ${pad(d.channel, 6)}  ${d.note}`,
    );
  });
  return lines;
}

async function deployToDevice(dev, opts, print) {
  const cfg = deployConfigFor(opts);
  print(`[DEPLOY] 开始部署 ${dev.name} (${dev.ip})`);
  try {
    const rc = await deployer.runSshDeploy(dev.ip, cfg, {
      user: opts.user || '',
      keyPath: opts.key || null,
      onLog: (text) => print(`[DEPLOY] ${text}`),
    });
    if (rc === 0) print('[DEPLOY] 部署完成，等待 Worker 入网');
    else print(`[DEPLOY] 部署失败（退出码 ${rc}），可改用手动部署`);
    return rc;
  } catch (err) {
    print(`[ERROR] 部署失败：${err.message}`);
    return -1;
  }
}

function logMasterEvent(ev) {
  if (ev.type === 'round') return;
  if (ev.type === 'node_join') {
    logger.emit('NODE', 'mahe.demo', [
      `节点入网：#${ev.id} ${ev.name}（${ev.cores} 核，score=${Number(ev.score).toFixed(2)}）`,
    ]);
  } else if (ev.type === 'node_dead') {
    logger.emit('WARN', 'mahe.demo', [`节点离线：#${ev.id} ${ev.name}`]);
  } else if (ev.type === 'node_removed') {
    logger.emit('NODE', 'mahe.demo', [`节点 #${ev.id} 已移出分组`]);
  } else if (ev.type === 'train_start') {
    logger.emit('TRAIN', 'mahe.demo', [`训练开始（${ev.dataset}，${ev.rounds} 轮）`]);
  } else if (ev.type === 'train_end') {
    logger.emit('TRAIN', 'mahe.demo', [
      `训练结束（round=${ev.round}${ev.reason ? `, ${ev.reason}` : ''}）`,
    ]);
  }
}

// ---------------------------------------------------------------------------
// 交互式控制台
// ---------------------------------------------------------------------------

async function playBanner(write) {
  const delay = process.stdout.isTTY ? 120 : 0;
  const lines = [
    '  __  __    _    _   _ _____ ',
    ' |  \\/  |  /_\\  | | | | ____|',
    ' | |\\/| | / _ \\ | |_| |  _|  ',
    ' | |  | |/ ___ \\|  _  | |___ ',
    ' |_|  |_/_/   \\_\\_| |_|_____|',
    '',
    'MAHE · 分布式 AI 训练框架',
    '把宿舍、办公室里的闲置电脑，变成一台能训练的 AI 集群',
    '────────────────────────────────────────────────────────',
  ];
  for (const line of lines) {
    write(line);
    if (delay) await sleep(delay);
  }
  write('[字幕] 控制台界面已就绪');
}

class ConsoleApp {
  constructor(opts) {
    this.opts = opts;
    this.settings = baseSettings(opts);
    this.bridge = null;
    this.master = null;
    this.workers = [];
    this.running = false;
    this.trainingPromise = null;
    this.status = 'booting';
    this.rounds = [];
    this.datasets = [];
    this.community = {};
    this.devices = [];
    this.agentHistory = [];
    this.rl = null;
    this.promptText = '';
    this.masterHost = masterHostFor(opts);
    this.tcpPort = intOpt(opts['tcp-port'], TCP_PORT);
    this.udpPort = intOpt(opts['udp-port'], UDP_PORT);
  }

  print(line) {
    if (this.rl && this.promptText && process.stdout.isTTY) {
      process.stdout.write(`\r\x1b[2K${line}\n`);
      this.rl.setPrompt(this.promptText);
      this.rl.prompt(true);
    } else {
      process.stdout.write(`${line}\n`);
    }
  }

  ask(question) {
    return new Promise((resolve) => {
      this.promptText = question;
      this.rl.setPrompt(question);
      this.rl.prompt();
      this.rl.once('line', (line) => {
        this.promptText = '';
        resolve(line.trim());
      });
    });
  }

  onMasterEvent(ev) {
    if (ev.type === 'round') {
      this.rounds.push(ev);
    } else if (ev.type === 'node_join') {
      this.print(`[NODE] 节点入网：#${ev.id} ${ev.name}（${ev.cores} 核，score=${Number(ev.score).toFixed(2)}）`);
    } else if (ev.type === 'node_dead') {
      this.print(`[WARN] 节点离线：#${ev.id} ${ev.name}`);
    } else if (ev.type === 'node_removed') {
      this.print(`[NODE] 节点 #${ev.id} 已移出分组`);
    } else if (ev.type === 'train_start') {
      this.print(`[TRAIN] 训练开始（${ev.dataset}，${ev.rounds} 轮）`);
    } else if (ev.type === 'train_end') {
      this.print(`[TRAIN] 训练结束（round=${ev.round}${ev.reason ? `, ${ev.reason}` : ''}）`);
    }
  }

  async refreshDatasets(quiet = false) {
    try {
      const info = await community.catalog(this.opts.community || undefined);
      this.datasets = info.datasets;
      this.community = info.community;
      if (!quiet) {
        this.print(`[DATA] 数据集目录：${info.datasets.length} 个（社区 ${info.community.configured ? info.community.url : '未配置'}）`);
        info.datasets.forEach((d, i) => {
          this.print(`  [${i + 1}] ${d.name} (${d.id}) · ${d.n_features} 维 · ${d.n_classes} 类 · ${d.size} 样本 · ${d.description || ''}`);
        });
      }
      return info;
    } catch (err) {
      if (!quiet) this.print(`[WARN] 数据集目录刷新失败：${err.message}`);
      return {
        datasets: data.listBuiltin(),
        community: { configured: false, url: '', count: 0 },
      };
    }
  }

  async initRuntime() {
    this.bridge = await startMasterCore(this.opts, (kind, text) => {
      this.print(`[${kind}] ${text}`);
    });
    const spec = data.normalize(this.settings.dataset);
    this.master = new MasterNode(this.bridge, {
      hidden: this.settings.hidden,
      dataset: spec,
      onEvent: (ev) => this.onMasterEvent(ev),
    });
    this.print('[INIT] 参数服务器、评估器与检查点模块就绪');
    this.print(`[INIT] 默认数据集：${spec.name}`);
    if (this.opts.test) {
      this.workers = spawnDemoWorkers(this.opts, (line) => this.print(line));
      this.print(`[INIT] 自测模式：已启动 ${this.workers.length} 个本地 Worker`);
    }
    this.status = 'ready';
    await this.refreshDatasets(true);
    this.print(`[INIT] 智能助手：${agent.status().enabled ? '已启用' : '待启用（设置 DEEPSEEK_API_KEY）'}`);
  }

  async startTraining(settings, { auto = false } = {}) {
    if (this.running) {
      this.print('[WARN] 训练已在进行中');
      return false;
    }
    if (!this.master) {
      this.print('[ERROR] 训练模块尚未初始化');
      return false;
    }
    const err = validateSettings(settings);
    if (err) {
      this.print(`[ERROR] ${err}`);
      return false;
    }
    const spec = data.normalize(settings.dataset);
    try {
      fs.mkdirSync(path.dirname(path.resolve(settings.model_path)), {
        recursive: true,
      });
    } catch (e) {
      this.print(`[ERROR] 保存目录不可用：${e.message}`);
      return false;
    }
    this.settings = settings;
    const est = data.estimate(
      spec,
      settings.rounds,
      settings.k_steps,
      settings.batch,
      settings.min_workers,
    );
    this.print(`[TRAIN] 开始训练：${spec.name} · ${settings.rounds} 轮 × ${settings.k_steps} 步 · batch=${settings.batch} · 等效 ${est.epochs} epoch（${est.verdict}）`);
    this.print(`[TRAIN] 模型保存位置：${settings.model_path}`);
    this.running = true;
    this.status = 'training';
    this.trainingPromise = (async () => {
      try {
        await this.master.train({
          rounds: settings.rounds,
          kSteps: settings.k_steps,
          batch: settings.batch,
          lr: settings.lr,
          minWorkers: settings.min_workers,
          ckptPath: settings.model_path,
          dataset: spec,
          waitTimeoutS: floatOpt(this.opts['wait-timeout'], 300),
        });
        if (this.master.stopFlag) {
          this.print('[WARN] 训练已停止');
          this.status = 'stopped';
        } else {
          this.print(`[TRAIN] 训练结束，模型已保存：${settings.model_path}`);
          this.status = 'done';
        }
      } catch (e) {
        this.print(`[ERROR] 训练异常：${e.message}`);
        this.status = 'error';
      } finally {
        this.running = false;
      }
    })();
    return true;
  }

  // 开始训练前：自动检测合格设备 → 安装训练后端 → 等待入网；返回应等待的最少 Worker 数（-1 表示取消）。
  async autoPrepareWorkers(settings) {
    const aliveBefore = (await this.master.nodes()).filter((n) => n.alive).length;
    let minWorkers = settings.min_workers;
    if (!autoDeployEnabled(this.opts)) return minWorkers;
    this.print('[AUTO] 自动检测符合要求的设备并安装训练后端…');
    const res = await autoDeploy.autoDeployWorkers(this.opts, {
      deployConfig: deployConfigFor(this.opts),
      onLog: (line) => this.print(line),
    });
    this.deploySummary = res;
    if (res.deployed > 0) {
      const expected = aliveBefore + res.deployed;
      const joinTimeout = floatOpt(this.opts['join-timeout'], DEFAULT_JOIN_TIMEOUT);
      this.print(`[AUTO] ${res.deployed} 台设备训练后端已启动，等待入网（最多 ${joinTimeout}s）…`);
      const aliveNow = await waitForAlive(
        this.master.core,
        expected,
        joinTimeout * 1000,
        (alive, want) => this.print(`[AUTO] Worker 入网进度：${alive}/${want}`),
      );
      minWorkers = Math.max(minWorkers, aliveNow);
      this.print(`[AUTO] 当前在线 Worker：${aliveNow} 台`);
    } else if (aliveBefore === 0) {
      this.print('[WARN] 未发现可自动部署的设备，也没有在线 Worker；可先用 [4] 扫描/手动部署，或加 --test 本机自测');
      const go = await this.ask('仍然开始等待 Worker 入网？[y/N]: ');
      if (!/^y(es)?$/i.test(go.trim())) return -1;
    }
    return minWorkers;
  }

  async interactiveStartTraining() {
    if (this.running) {
      this.print('[WARN] 训练已在进行中');
      return;
    }
    const info = await this.refreshDatasets(true);
    const list = info.datasets;
    if (!list.length) {
      this.print('[ERROR] 没有可用数据集');
      return;
    }
    this.print('可用数据集：');
    list.forEach((d, i) => {
      this.print(`  [${i + 1}] ${d.name} (${d.id}) · ${d.n_features} 维 · ${d.n_classes} 类 · ${d.size} 样本`);
      this.print(`      ${d.description || ''} · 推荐 rounds=${(d.recommended || {}).rounds ?? 20} k_steps=${(d.recommended || {}).k_steps ?? 20} batch=${(d.recommended || {}).batch ?? 64}`);
    });
    const pick = await this.ask(`选择数据集 [1-${list.length}]（默认 1）: `);
    const idx = pick === '' ? 0 : Number(pick) - 1;
    if (!Number.isInteger(idx) || idx < 0 || idx >= list.length) {
      this.print('[WARN] 无效选择，已取消');
      return;
    }
    const spec = list[idx];
    const rec = spec.recommended || {};
    const defRounds = rec.rounds ?? 20;
    const defK = rec.k_steps ?? 20;
    const defBatch = rec.batch ?? 64;
    const roundsRaw = await this.ask(`轮数 rounds [${defRounds}]: `);
    const kRaw = await this.ask(`每轮步数 k_steps [${defK}]: `);
    const batchRaw = await this.ask(`批大小 batch [${defBatch}]: `);
    const lrRaw = await this.ask('学习率 lr [0.5]: ');
    const defPath = this.settings.model_path;
    const pathRaw = await this.ask(`模型保存位置 [${defPath}]: `);

    let modelPath = pathRaw || defPath;
    if (!path.extname(modelPath)) modelPath += '.npz';
    const settings = {
      ...this.settings,
      dataset: spec.id,
      dataset_name: spec.name,
      rounds: roundsRaw === '' ? defRounds : Number(roundsRaw),
      k_steps: kRaw === '' ? defK : Number(kRaw),
      batch: batchRaw === '' ? defBatch : Number(batchRaw),
      lr: lrRaw === '' ? 0.5 : Number(lrRaw),
      model_path: modelPath,
    };
    const err = validateSettings(settings);
    if (err) {
      this.print(`[ERROR] ${err}`);
      return;
    }
    const est = data.estimate(
      spec,
      settings.rounds,
      settings.k_steps,
      settings.batch,
      settings.min_workers,
    );
    this.print(`[估算] 总步数 ${est.steps_total} · 每轮样本 ${est.samples_per_round} · 等效 ${est.epochs} epoch（${est.verdict}）`);
    const confirm = (await this.ask('确认开始训练？[Y/n]: ')).toLowerCase();
    if (confirm === 'n' || confirm === 'no') {
      this.print('[UI] 已取消');
      return;
    }
    const minWorkers = await this.autoPrepareWorkers(settings);
    if (minWorkers < 0) {
      this.print('[UI] 已取消');
      return;
    }
    await this.startTraining({ ...settings, min_workers: minWorkers });
  }

  stopTraining() {
    if (!this.running || !this.master) {
      this.print('[UI] 当前没有进行中的训练');
      return;
    }
    this.master.stopFlag = true;
    this.print('[WARN] 收到停止训练指令');
  }

  async showStatus() {
    this.print(`状态：${this.status}${this.running ? '（训练中）' : ''}`);
    this.print(`主控地址：${this.masterHost} · TCP ${this.tcpPort} / UDP ${this.udpPort}`);
    const impl = await this.bridge.kernelImpl();
    this.print(`计算内核：${impl}`);
    const nodes = await this.master.nodes();
    if (!nodes.length) {
      this.print('节点：暂无');
    } else {
      this.print(`节点（${nodes.length}）：`);
      for (const n of nodes) {
        this.print(`  #${n.id} ${n.name} · ${n.cores} 核 · score=${Number(n.score).toFixed(2)} · ${n.alive ? '在线' : '离线'}`);
      }
    }
    const last = this.rounds.slice(-5);
    if (last.length) {
      this.print('最近轮次：');
      for (const r of last) {
        this.print(`  round=${r.round} workers=${r.workers} loss=${r.eval_loss} acc=${r.eval_acc}`);
      }
    }
  }

  async interactiveScanDeploy() {
    this.print('[SCAN] 正在扫描局域网…');
    const devices = await lanScan.scanDevices({
      subnet: this.opts.subnet || undefined,
      onDevice: (dev) => {
        this.print(`[SCAN] 发现 ${dev.name}（${dev.type}）· ${dev.ip}${dev.candidate ? '' : '（非候选）'}`);
      },
      onLog: (kind, text) => this.print(`[${kind}] ${text}`),
    });
    this.devices = devices;
    const showAll = Boolean(this.opts.all);
    const shown = devices.filter((d) => showAll || d.candidate);
    if (!shown.length) {
      this.print('[WARN] 没有候选设备；可用 mahe scan --all 查看全部在线主机');
      return;
    }
    this.print('');
    for (const line of formatDeviceTable(shown)) this.print(line);
    this.print('');
    const answer = await this.ask('输入序号部署（可多选，如 1,3）；a=自动部署全部合格设备；m=生成手动脚本；回车=返回: ');
    if (!answer) return;
    if (answer.toLowerCase() === 'm') {
      await this.interactiveManualScript();
      return;
    }
    if (answer.toLowerCase() === 'a') {
      const targets = autoDeploy.selectDeployTargets(this.devices);
      if (!targets.length) {
        this.print('[WARN] 没有可自动部署的合格设备（需开放 SSH 且未运行 MAHE）');
        return;
      }
      const ok = await this.ask(`自动部署全部 ${targets.length} 台合格设备（安装训练后端并启动 Worker）？[y/N]: `);
      if (!/^y(es)?$/i.test(ok.trim())) {
        this.print('[UI] 已取消');
        return;
      }
      for (const dev of targets) {
        await deployToDevice(dev, this.opts, (line) => this.print(line));
      }
      return;
    }
    const idxs = answer
      .split(/[,\s]+/)
      .map((s) => Number(s) - 1)
      .filter((i) => Number.isInteger(i) && i >= 0 && i < shown.length);
    if (!idxs.length) {
      this.print('[WARN] 无效序号');
      return;
    }
    const targets = [...new Set(idxs)].map((i) => shown[i]);
    for (const dev of targets) {
      if (dev.channel !== 'ssh') {
        this.print(`[WARN] ${dev.name}（${dev.ip}）未开放 SSH，请使用手动部署脚本`);
        continue;
      }
      const ok = await this.ask(`确认部署到 ${dev.name}（${dev.ip}）？[y/N]: `);
      if (!/^y(es)?$/i.test(ok.trim())) {
        this.print('[UI] 已跳过');
        continue;
      }
      await deployToDevice(dev, this.opts, (line) => this.print(line));
    }
  }

  async interactiveManualScript() {
    const plat = (await this.ask('目标平台 [1] POSIX / [2] Windows PowerShell（默认 1）: ')).trim();
    const name = plat === '2' ? 'windows' : 'posix';
    const script = deployer.scriptFor(deployConfigFor(this.opts), name);
    const file = name === 'windows' ? 'mahe-deploy-worker.ps1' : 'mahe-deploy-worker.sh';
    fs.writeFileSync(file, script, 'utf8');
    if (name === 'posix') {
      try {
        fs.chmodSync(file, 0o755);
      } catch {
        // Windows 上忽略
      }
    }
    this.print(`[OK] 手动部署脚本已生成：${path.resolve(file)}`);
    this.print(deployer.manualHint(deployConfigFor(this.opts)));
  }

  async interactiveNodeManage() {
    const nodes = await this.master.nodes();
    if (!nodes.length) {
      this.print('暂无节点');
      return;
    }
    nodes.forEach((n, i) => {
      this.print(`  [${i + 1}] #${n.id} ${n.name} · ${n.cores} 核 · ${n.alive ? '在线' : '离线'}`);
    });
    const ans = (await this.ask('输入序号移出节点；a=清空全部；回车=返回: ')).trim();
    if (!ans) return;
    if (ans.toLowerCase() === 'a') {
      const ids = await this.master.clearNodes();
      this.print(`[NODE] 已清空 ${ids.length} 个节点`);
      return;
    }
    const idx = Number(ans) - 1;
    if (!Number.isInteger(idx) || idx < 0 || idx >= nodes.length) {
      this.print('[WARN] 无效序号');
      return;
    }
    const node = nodes[idx];
    const ok = await this.ask(`确认移出节点 #${node.id} ${node.name}？[y/N]: `);
    if (/^y(es)?$/i.test(ok.trim())) {
      await this.master.kick(node.id);
      this.print(`[NODE] 节点 ${node.id} 已移出分组`);
    }
  }

  async interactiveAgent() {
    const info = agent.status();
    if (!info.enabled) {
      this.print(`[WARN] ${info.hint}`);
      return;
    }
    const text = await this.ask('你: ');
    if (!text) return;
    try {
      const reply = await agent.ask(text, this.agentHistory);
      this.agentHistory.push(
        { role: 'user', content: text },
        { role: 'assistant', content: reply },
      );
      this.print(`助手: ${reply}`);
    } catch (err) {
      this.print(`[ERROR] ${err.message}`);
    }
  }

  showMenu() {
    this.print('');
    this.print('──────── MAHE 控制台 ────────');
    this.print(`状态：${this.status}${this.running ? '（训练中）' : ''} · 主控 ${this.masterHost}`);
    this.print('[1] 开始训练（自动检测并部署合格设备）  [2] 停止训练  [3] 查看状态');
    this.print('[4] 扫描局域网并部署子端                [5] 生成手动部署脚本');
    this.print('[6] 节点管理        [7] 刷新数据集目录  [8] 智能助手');
    this.print('[9] 退出');
  }

  async handleMenu(choice) {
    switch (choice) {
      case '1':
        await this.interactiveStartTraining();
        break;
      case '2':
        this.stopTraining();
        break;
      case '3':
        await this.showStatus();
        break;
      case '4':
        await this.interactiveScanDeploy();
        break;
      case '5':
        await this.interactiveManualScript();
        break;
      case '6':
        await this.interactiveNodeManage();
        break;
      case '7':
        await this.refreshDatasets(false);
        break;
      case '8':
        await this.interactiveAgent();
        break;
      default:
        this.print(`[WARN] 未知选项：${choice}`);
    }
  }

  async menuLoop() {
    this.rl = readline.createInterface({
      input: process.stdin,
      output: process.stdout,
      terminal: Boolean(process.stdin.isTTY),
    });
    try {
      for (;;) {
        this.showMenu();
        const choice = await this.ask('mahe> ');
        if (['9', 'q', 'quit', 'exit'].includes(choice)) break;
        if (!choice) continue;
        try {
          await this.handleMenu(choice);
        } catch (err) {
          this.print(`[ERROR] ${err.message}`);
        }
      }
    } finally {
      if (this.rl) {
        this.rl.close();
        this.rl = null;
      }
    }
    await this.shutdown();
  }

  async shutdown() {
    if (this.master) this.master.stopFlag = true;
    if (this.trainingPromise) {
      try {
        await this.trainingPromise;
      } catch {
        // 忽略
      }
    }
    killWorkers(this.workers);
    this.workers = [];
    if (this.bridge) {
      await this.bridge.close();
      this.bridge = null;
    }
    logger.setSink(null);
  }

  async start() {
    logger.setSink((line) => this.print(line));
    if (!this.opts['no-banner']) {
      await playBanner((line) => this.print(line));
    }
    this.print('[UI] 控制台初始化完成，通知训练模块开始初始化');
    await this.initRuntime();
    this.print('[INIT] 训练模块初始化完成');
    this.print(`[INIT] 环境已就绪：主控地址 ${this.masterHost}，输入编号选择操作`);

    if (this.opts.test) {
      this.print('[INIT] 自测模式：自动拉起 2 个本地 Worker 并开始训练');
      const settings = {
        ...this.settings,
        min_workers: Math.max(2, this.settings.min_workers),
      };
      await this.startTraining(settings, { auto: true });
      if (!process.stdin.isTTY) {
        if (this.trainingPromise) await this.trainingPromise;
        await this.shutdown();
        return;
      }
    }
    await this.menuLoop();
  }
}

// ---------------------------------------------------------------------------
// 非交互子命令
// ---------------------------------------------------------------------------

async function runHeadlessMaster(opts) {
  const settings = baseSettings(opts);
  const err = validateSettings(settings);
  if (err) throw new Error(err);
  const spec = data.normalize(settings.dataset);
  const info = (kind, text) => logger.emit(kind, 'mahe.demo', [text]);

  const bridge = await startMasterCore(opts, info);
  const master = new MasterNode(bridge, {
    hidden: settings.hidden,
    dataset: spec,
    onEvent: logMasterEvent,
  });
  const workers = opts.test
    ? spawnDemoWorkers(opts, (line) => process.stderr.write(line + '\n'))
    : [];
  if (workers.length) {
    info('INIT', `自测模式：已启动 ${workers.length} 个本地 Worker`);
  }
  const onSigint = () => {
    master.stopFlag = true;
  };
  process.once('SIGINT', onSigint);
  try {
    fs.mkdirSync(path.dirname(path.resolve(settings.model_path)), {
      recursive: true,
    });
    let minWorkers = opts.test
      ? Math.max(2, settings.min_workers)
      : settings.min_workers;
    if (!opts.test && autoDeployEnabled(opts)) {
      const aliveBefore = await bridge.schedulerAliveCount();
      info('AUTO', '自动检测符合要求的设备并安装训练后端…');
      const res = await autoDeploy.autoDeployWorkers(opts, {
        deployConfig: deployConfigFor(opts),
        onLog: (line) => info('AUTO', line),
      });
      if (res.deployed > 0) {
        const joinTimeout = floatOpt(opts['join-timeout'], DEFAULT_JOIN_TIMEOUT);
        info('AUTO', `${res.deployed} 台设备训练后端已启动，等待入网（最多 ${joinTimeout}s）…`);
        const aliveNow = await waitForAlive(
          bridge,
          aliveBefore + res.deployed,
          joinTimeout * 1000,
          (alive, want) => info('AUTO', `Worker 入网进度：${alive}/${want}`),
        );
        minWorkers = Math.max(minWorkers, aliveNow);
      } else if (aliveBefore === 0) {
        info('WARN', '未发现可自动部署的设备，也没有在线 Worker');
      }
    }
    const est = data.estimate(
      spec,
      settings.rounds,
      settings.k_steps,
      settings.batch,
      minWorkers,
    );
    info('TRAIN', `开始训练：${spec.name} · ${settings.rounds} 轮 × ${settings.k_steps} 步 · batch=${settings.batch} · 等效 ${est.epochs} epoch（${est.verdict}）`);
    info('TRAIN', `模型保存位置：${settings.model_path}`);
    await master.train({
      rounds: settings.rounds,
      kSteps: settings.k_steps,
      batch: settings.batch,
      lr: settings.lr,
      minWorkers,
      ckptPath: settings.model_path,
      dataset: spec,
      waitTimeoutS: floatOpt(opts['wait-timeout'], 300),
    });
  } finally {
    process.removeListener('SIGINT', onSigint);
    killWorkers(workers);
    await bridge.close();
  }
}

async function runWorker(opts) {
  const log = logger.createLogger('mahe.worker');
  const score = microBenchmark();
  log.info('算力基准分：%.2f', score);

  const bridge = new CoreBridge();
  const ok = await bridge.startWorker({
    name: opts.name || `worker-${process.pid}`,
    token: opts.token || DEFAULT_TOKEN,
    masterHost: opts.master || '',
    masterPort: intOpt(opts['master-port'], TCP_PORT),
    udpPort: intOpt(opts['udp-port'], UDP_PORT),
    score,
    heartbeatMs: 3000,
    discoveryTimeoutMs: 10000,
  });
  if (!ok) {
    await bridge.close();
    throw new Error('worker 入网失败（未发现 master 或 token 不匹配）');
  }
  log.info('已入网，等待 node_id 分配…');
  let id = 0;
  for (let i = 0; i < 100; i++) {
    id = await bridge.selfId();
    if (id !== 0) break;
    await sleep(50);
  }
  log.info('node_id=%d，等待任务…', id);

  const worker = new WorkerNode(bridge, { hidden: intOpt(opts.hidden, 32) });
  try {
    while (!worker.stopFlag && (await bridge.isRunning())) {
      await sleep(200);
    }
  } catch (err) {
    if (!worker.stopFlag) log.error('worker 运行异常：%s', err.message);
  } finally {
    await bridge.close();
    log.info('worker 已退出');
  }
}

async function runScanCommand(opts) {
  const devices = await lanScan.scanDevices({
    subnet: opts.subnet || undefined,
    onLog: (kind, text) => process.stderr.write(`[${kind}] ${text}\n`),
  });
  if (opts.json) {
    process.stdout.write(`${JSON.stringify(devices, null, 2)}\n`);
    return;
  }
  const showAll = Boolean(opts.all);
  const shown = devices.filter((d) => showAll || d.candidate);
  if (!shown.length) {
    process.stdout.write('[WARN] 没有候选设备；可用 mahe scan --all 查看全部在线主机\n');
    return;
  }
  for (const line of formatDeviceTable(shown)) process.stdout.write(`${line}\n`);
  if (!process.stdin.isTTY || opts['no-prompt']) return;

  const rl = readline.createInterface({ input: process.stdin, output: process.stdout });
  const ask = (q) =>
    new Promise((resolve) => {
      rl.question(q, (answer) => resolve(answer.trim()));
    });
  try {
    const answer = await ask('输入序号部署（可多选，如 1,3）；m=生成手动脚本；回车=退出: ');
    if (!answer) return;
    if (answer.toLowerCase() === 'm') {
      const platform = await ask('目标平台 [posix/windows]（默认 posix）: ');
      const name = platform.toLowerCase() === 'windows' ? 'windows' : 'posix';
      process.stdout.write(`${deployer.scriptFor(deployConfigFor(opts), name)}\n`);
      return;
    }
    const idxs = answer
      .split(/[,\s]+/)
      .map((s) => Number(s) - 1)
      .filter((i) => Number.isInteger(i) && i >= 0 && i < shown.length);
    if (!idxs.length) {
      process.stdout.write('[WARN] 无效序号\n');
      return;
    }
    for (const idx of [...new Set(idxs)]) {
      const dev = shown[idx];
      if (dev.channel !== 'ssh') {
        process.stdout.write(`[WARN] ${dev.name}（${dev.ip}）未开放 SSH，请使用手动部署脚本\n`);
        continue;
      }
      const ok = await ask(`确认部署到 ${dev.name}（${dev.ip}）？[y/N]: `);
      if (!/^y(es)?$/i.test(ok)) {
        process.stdout.write('[UI] 已跳过\n');
        continue;
      }
      await deployToDevice(dev, opts, (line) => process.stdout.write(`${line}\n`));
    }
  } finally {
    rl.close();
  }
}

async function runDeployCommand(opts) {
  const cfg = deployConfigFor(opts);
  if (opts.script !== undefined) {
    const platform = opts.script === true ? 'posix' : String(opts.script);
    const script = deployer.scriptFor(cfg, platform);
    if (opts.output) {
      fs.writeFileSync(String(opts.output), script, 'utf8');
      process.stderr.write(`[OK] 部署脚本已写入：${path.resolve(String(opts.output))}\n`);
    } else {
      process.stdout.write(script);
    }
    return;
  }
  if (!opts.host) {
    throw new Error('用法：mahe deploy --host <IP> [--user u] [--key 路径]  或  mahe deploy --script posix|windows [--output 文件]');
  }
  process.stderr.write(`[DEPLOY] 目标：${opts.host}\n`);
  const rc = await deployer.runSshDeploy(String(opts.host), cfg, {
    user: opts.user || '',
    keyPath: opts.key || null,
    onLog: (text) => process.stderr.write(`${text}\n`),
  });
  process.exitCode = rc === 0 ? 0 : 1;
}

async function runDatasetsCommand(opts) {
  const info = await community.catalog(opts.community || undefined);
  if (opts.json) {
    process.stdout.write(`${JSON.stringify(info, null, 2)}\n`);
    return;
  }
  process.stdout.write(`数据集目录（${info.datasets.length} 个；社区：${info.community.configured ? info.community.url : '未配置'}）\n`);
  info.datasets.forEach((d, i) => {
    process.stdout.write(`  [${i + 1}] ${d.name} (${d.id})\n`);
    process.stdout.write(`      ${d.n_features} 维 · ${d.n_classes} 类 · ${d.size} 样本 · 生成器 ${d.generator}\n`);
    process.stdout.write(`      ${d.description || ''}\n`);
    const rec = d.recommended || {};
    process.stdout.write(`      推荐：rounds=${rec.rounds ?? 20} k_steps=${rec.k_steps ?? 20} batch=${rec.batch ?? 64}\n`);
  });
}

async function runAskCommand(opts) {
  const text = opts.text || opts._.join(' ');
  if (!text) throw new Error('用法：mahe ask "你的问题"');
  try {
    const reply = await agent.ask(text, []);
    process.stdout.write(`${reply}\n`);
  } catch (err) {
    throw new Error(err.message);
  }
}

function helpText() {
  return `MAHE · 分布式 AI 训练框架（Node.js CLI）

用法：
  mahe [console] [选项]             交互式控制台（默认；先显示字幕，再初始化训练模块）
  mahe train [选项]                 无界面 Master：直接等待 Worker 并开始训练
  mahe worker [选项]                作为子端 Worker 入网
  mahe scan [--subnet CIDR] [--all] 扫描局域网设备（默认只显示候选设备）
  mahe deploy --host <IP>           通过 SSH 部署子端（拉取源码并编译）
  mahe deploy --script posix|windows [--output 文件]
                                    生成手动部署脚本
  mahe datasets [--community URL]   查看内置 / 社区数据集目录
  mahe ask "问题"                   智能助手（需 DEEPSEEK_API_KEY）
  mahe version                      显示版本
  mahe help                         显示帮助

常用选项：
  --role master|worker|demo         兼容旧用法（等价于对应子命令 / --test）
  -t, --test                        自测：拉起 2 个本地 Worker 并自动开始训练
  --dataset <id>                    数据集 id（默认 ${data.DEFAULT_DATASET_ID}）
  --rounds <n> --k-steps <n> --batch <n> --lr <f> --hidden <n>
  --min-workers <n>                 开始训练前等待的最少 Worker 数（默认 1）
  --ckpt <path>                     模型保存路径（默认 checkpoints/mahe_model.npz）
  --token <token>                   集群令牌（默认 ${DEFAULT_TOKEN}，真实部署请替换）
  --cluster-name <name>             集群名（默认 mahe-demo）
  --tcp-port <n> --udp-port <n>     Master 端口（默认 ${TCP_PORT} / ${UDP_PORT}）
  --master <IP> --master-port <n>   Worker 直连 Master（省略 --master 则 UDP 自动发现）
  --name <name>                     Worker 名称
  --advertise-host <IP>             告知子端的 Master 地址（默认取本机局域网 IP）
  --subnet <CIDR>                   扫描网段（默认按本机 IPv4 推导 /24）
  --all                             扫描时显示全部在线主机
  --community <base>                社区数据集目录地址（或 MAHE_COMMUNITY_URL）
  --repo <url> --branch <name>      子端部署仓库与分支（默认当前仓库 origin / 当前分支）
  --user <user> --key <path>        SSH 部署用户名与私钥
  --wait-timeout <s>                等待 Worker 入网的最长秒数（默认 300）
  --auto-deploy / --no-auto-deploy  开始训练前自动检测并部署合格设备（默认开启，--test 除外）
  --join-timeout <s>                自动部署后等待子端入网的秒数（默认 60）
  --no-banner                       跳过启动字幕
  -h, --help                        显示帮助
  -v, --version                     显示版本

示例：
  node build.js --test                          # 构建并运行 C++ 单测
  node build.js                                 # 构建 C++ 核心与桥接程序
  node node/bin/mahe.js                         # 交互式控制台（干净启动）
  node node/bin/mahe.js --test --rounds 20      # 自测：2 个本地 Worker + 自动训练
  node node/bin/mahe.js train --no-auto-deploy  # 仅等待已有 Worker，不自动扫描部署
  node node/bin/mahe.js worker --master 192.168.1.10
  node node/bin/mahe.js scan --subnet 192.168.1.0/24
`;
}

async function main(argv = process.argv.slice(2)) {
  const opts = parseArgs(argv);
  if (opts.version) {
    process.stdout.write(`mahe ${VERSION}\n`);
    return;
  }
  if (opts.help) {
    process.stdout.write(helpText());
    return;
  }

  const KNOWN = new Set([
    'console', 'master', 'train', 'worker', 'scan', 'deploy',
    'datasets', 'ask', 'version', 'demo', 'help',
  ]);
  const role = String(opts.role || '').toLowerCase();
  let cmd = opts._.shift() || '';

  if (cmd && !KNOWN.has(cmd)) {
    if (role) {
      opts._.unshift(cmd);
      cmd = '';
    } else {
      throw new Error(`未知命令：${cmd}。运行 mahe help 查看用法。`);
    }
  }
  if (!cmd) {
    if (role === 'worker') cmd = 'worker';
    else if (role === 'demo') {
      cmd = 'console';
      opts.test = true;
    } else if (role === 'master') cmd = 'console';
    else {
      const envRole = (process.env.MAHE_ENGINE_ROLE || '').toLowerCase();
      if (envRole === 'worker') cmd = 'worker';
      else if (envRole === 'demo') {
        cmd = 'console';
        opts.test = true;
      } else cmd = 'console';
    }
  }
  if (cmd === 'demo') {
    cmd = 'console';
    opts.test = true;
  }
  if (cmd === 'help') {
    process.stdout.write(helpText());
    return;
  }
  if (cmd === 'version') {
    process.stdout.write(`mahe ${VERSION}\n`);
    return;
  }

  switch (cmd) {
    case 'console':
    case 'master': {
      const app = new ConsoleApp(opts);
      await app.start();
      break;
    }
    case 'train':
      await runHeadlessMaster(opts);
      break;
    case 'worker':
      await runWorker(opts);
      break;
    case 'scan':
      await runScanCommand(opts);
      break;
    case 'deploy':
      await runDeployCommand(opts);
      break;
    case 'datasets':
      await runDatasetsCommand(opts);
      break;
    case 'ask':
      await runAskCommand(opts);
      break;
    default:
      throw new Error(`未知命令：${cmd}`);
  }
}

module.exports = {
  main,
  parseArgs,
  baseSettings,
  validateSettings,
  helpText,
  formatDeviceTable,
  autoDeployEnabled,
  ConsoleApp,
  VERSION,
  LIMITS,
  DEFAULT_TOKEN,
  TCP_PORT,
  UDP_PORT,
  DEFAULT_JOIN_TIMEOUT,
};
