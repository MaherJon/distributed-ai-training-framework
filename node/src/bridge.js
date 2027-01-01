'use strict';

// C++ 核心桥接进程的 Node.js 封装：spawn mahe-bridge，通过 stdin/stdout
// 行协议发送命令、接收应答与异步事件（消息 / 节点加入 / 节点离线）。

const { spawn } = require('node:child_process');
const readline = require('node:readline');
const path = require('node:path');
const fs = require('node:fs');

const MSG = Object.freeze({
  HELLO: 0x01,
  HELLO_ACK: 0x02,
  HEARTBEAT: 0x03,
  TASK_ASSIGN: 0x10,
  TASK_PROGRESS: 0x11,
  GRAD_PUSH: 0x12,
  PARAM_SYNC: 0x13,
  TASK_ACK: 0x14,
  TASK_FAIL: 0x15,
  CHECKPOINT_NOTICE: 0x20,
  BYE: 0x7f,
});

function findBridge() {
  const env = process.env.MAHE_BRIDGE;
  if (env && fs.existsSync(env)) return env;
  const exe = process.platform === 'win32' ? 'mahe-bridge.exe' : 'mahe-bridge';
  const candidates = [
    path.join(__dirname, '..', 'native', exe),
    path.join(__dirname, '..', '..', 'build', 'bin', exe),
  ];
  for (const c of candidates) {
    if (fs.existsSync(c)) return c;
  }
  throw new Error(
    `未找到 C++ 核心桥接程序（${exe}）。请先运行 node build.js 构建。`,
  );
}

// 字符串参数：Base64；空串用 '-' 占位（避免命令行缺参数）
function encArg(value) {
  const s = value === undefined || value === null ? '' : String(value);
  return s.length ? Buffer.from(s, 'utf8').toString('base64') : '-';
}

function decArg(tok) {
  if (!tok || tok === '-') return '';
  return Buffer.from(tok, 'base64').toString('utf8');
}

// 二进制负载参数：Base64；空负载用 '-' 占位
function binArg(buf) {
  if (!buf || buf.length === 0) return '-';
  return Buffer.from(buf).toString('base64');
}

function f32ToB64(arr) {
  const buf = Buffer.alloc(arr.length * 4);
  for (let i = 0; i < arr.length; i++) buf.writeFloatLE(arr[i], i * 4);
  return buf.toString('base64');
}

function b64ToF32(b64) {
  if (!b64) return new Float32Array(0);
  const buf = Buffer.from(b64, 'base64');
  const out = new Float32Array(Math.floor(buf.length / 4));
  for (let i = 0; i < out.length; i++) out[i] = buf.readFloatLE(i * 4);
  return out;
}

class CoreBridge {
  constructor(binPath = findBridge()) {
    this.binPath = binPath;
    this._seq = 0;
    this._pending = new Map();
    this._exited = false;
    this._stderr = '';
    this.messageHandler = null;
    this.nodeJoinHandler = null;
    this.nodeDeadHandler = null;

    this.proc = spawn(binPath, [], {
      stdio: ['pipe', 'pipe', 'pipe'],
      windowsHide: true,
    });
    this.proc.stderr.on('data', (chunk) => {
      this._stderr += chunk.toString('utf8');
      if (this._stderr.length > 8192) this._stderr = this._stderr.slice(-8192);
    });
    this.proc.on('error', (err) => {
      this._failAll(new Error(`C++ 核心桥接启动失败：${err.message}`));
    });
    this.proc.on('exit', (code, signal) => {
      this._exited = true;
      this._failAll(new Error(`C++ 核心桥接已退出（code=${code}, signal=${signal}）`));
    });

    const rl = readline.createInterface({
      input: this.proc.stdout,
      crlfDelay: Infinity,
    });
    rl.on('line', (line) => this._onLine(line));
  }

  _failAll(err) {
    for (const entry of this._pending.values()) entry.reject(err);
    this._pending.clear();
  }

  _onLine(line) {
    if (!line) return;
    if (line.startsWith('OK')) {
      const rest = line.slice(2).replace(/^ /, '');
      const sp = rest.indexOf(' ');
      const id = Number(sp < 0 ? rest : rest.slice(0, sp));
      const data = sp < 0 ? '' : rest.slice(sp + 1);
      const entry = this._pending.get(id);
      if (entry) {
        this._pending.delete(id);
        entry.resolve(data);
      }
      return;
    }
    if (line.startsWith('ERR ')) {
      const rest = line.slice(4);
      const sp = rest.indexOf(' ');
      const id = Number(sp < 0 ? rest : rest.slice(0, sp));
      const msg = sp < 0 ? '' : decArg(rest.slice(sp + 1));
      const entry = this._pending.get(id);
      if (entry) {
        this._pending.delete(id);
        entry.reject(new Error(msg || 'bridge error'));
      }
      return;
    }
    if (line.startsWith('EV ')) {
      const parts = line.split(' ');
      const kind = parts[1];
      if (kind === 'MSG') {
        const nodeId = Number(parts[2] || 0);
        const type = Number(parts[3] || 0);
        const flags = Number(parts[4] || 0);
        const requestId = Number(parts[5] || 0);
        const payload = parts[6]
          ? Buffer.from(parts[6], 'base64')
          : Buffer.alloc(0);
        if (this.messageHandler) {
          try {
            this.messageHandler(nodeId, { type, flags, requestId, payload });
          } catch {
            // 回调异常不应终止桥接读取
          }
        }
      } else if (kind === 'JOIN' || kind === 'DEAD') {
        const info = {
          id: Number(parts[2] || 0),
          addr: decArg(parts[3]),
          name: decArg(parts[4]),
          cores: Number(parts[5] || 0),
          mem_mb: Number(parts[6] || 0),
          has_avx2: parts[7] === '1',
          score: Number(parts[8] || 1),
          alive: kind === 'JOIN',
        };
        const fn = kind === 'JOIN' ? this.nodeJoinHandler : this.nodeDeadHandler;
        if (fn) {
          try {
            fn(info);
          } catch {
            // 同上
          }
        }
      }
    }
  }

  _cmd(...tokens) {
    if (this._exited) {
      return Promise.reject(new Error('C++ 核心桥接已退出'));
    }
    const id = ++this._seq;
    return new Promise((resolve, reject) => {
      this._pending.set(id, { resolve, reject });
      this.proc.stdin.write(`${id} ${tokens.join(' ')}\n`, (err) => {
        if (err) {
          const entry = this._pending.get(id);
          if (entry) {
            this._pending.delete(id);
            entry.reject(err);
          }
        }
      });
    });
  }

  setMessageHandler(fn) {
    this.messageHandler = fn;
  }

  setOnNodeJoin(fn) {
    this.nodeJoinHandler = fn;
  }

  setOnNodeDead(fn) {
    this.nodeDeadHandler = fn;
  }

  async ping() {
    return this._cmd('PING');
  }

  async kernelImpl() {
    return this._cmd('KERNEL_IMPL');
  }

  async startMaster(cfg = {}) {
    const data = await this._cmd(
      'START_MASTER',
      encArg(cfg.clusterName ?? cfg.cluster_name ?? 'mahe-cluster'),
      encArg(cfg.token ?? ''),
      cfg.tcpPort ?? cfg.tcp_port ?? 47820,
      cfg.udpPort ?? cfg.udp_port ?? 47821,
      cfg.enableBeacon === false || cfg.enable_beacon === false ? 0 : 1,
      cfg.heartbeatTimeoutMs ?? cfg.heartbeat_timeout_ms ?? 10000,
    );
    return data === '1';
  }

  async startWorker(cfg = {}) {
    const data = await this._cmd(
      'START_WORKER',
      encArg(cfg.name ?? cfg.node_name ?? ''),
      encArg(cfg.token ?? ''),
      encArg(cfg.masterHost ?? cfg.master_host ?? ''),
      cfg.masterPort ?? cfg.master_port ?? 47820,
      cfg.udpPort ?? cfg.udp_port ?? 47821,
      cfg.score ?? 1,
      cfg.heartbeatMs ?? cfg.heartbeat_ms ?? 3000,
      cfg.discoveryTimeoutMs ?? cfg.discovery_timeout_ms ?? 10000,
    );
    return data === '1';
  }

  async stop() {
    if (this._exited) return;
    try {
      await this._cmd('STOP');
    } catch {
      // 已退出时忽略
    }
  }

  async isRunning() {
    return (await this._cmd('IS_RUNNING')) === '1';
  }

  async isMaster() {
    return (await this._cmd('IS_MASTER')) === '1';
  }

  async selfId() {
    return Number(await this._cmd('SELF_ID'));
  }

  async sendTo(nodeId, msg) {
    const data = await this._cmd(
      'SEND',
      nodeId,
      msg.type,
      msg.flags || 0,
      msg.requestId || 0,
      binArg(msg.payload),
    );
    return data === '1';
  }

  async broadcast(msg) {
    await this._cmd(
      'BROADCAST',
      msg.type,
      msg.flags || 0,
      msg.requestId || 0,
      binArg(msg.payload),
    );
  }

  async sendToMaster(msg) {
    const data = await this._cmd(
      'SEND_MASTER',
      msg.type,
      msg.flags || 0,
      msg.requestId || 0,
      binArg(msg.payload),
    );
    return data === '1';
  }

  async reportProgress(p) {
    await this._cmd('REPORT_PROGRESS', Number(p));
  }

  async schedulerNodes() {
    const data = await this._cmd('SCHED_NODES');
    if (!data) return [];
    return data
      .split(';')
      .filter(Boolean)
      .map((chunk) => {
        const [id, addr, name, cores, mem, avx2, score, alive] = chunk.split(',');
        return {
          id: Number(id),
          addr: decArg(addr),
          name: decArg(name),
          cores: Number(cores),
          mem_mb: Number(mem),
          has_avx2: avx2 === '1',
          score: Number(score),
          alive: alive === '1',
        };
      });
  }

  async schedulerAliveCount() {
    return Number(await this._cmd('SCHED_ALIVE'));
  }

  async schedulerRemoveNode(nodeId) {
    await this._cmd('SCHED_REMOVE', nodeId);
  }

  async schedulerWeightedSplit(total) {
    const data = await this._cmd('SCHED_SPLIT', total);
    const map = new Map();
    if (!data) return map;
    for (const part of data.split(';')) {
      if (!part) continue;
      const [id, size] = part.split(':');
      map.set(Number(id), Number(size));
    }
    return map;
  }

  async schedulerCreateTask() {
    return Number(await this._cmd('SCHED_CREATE_TASK'));
  }

  async schedulerAssignTask(taskId, nodeId) {
    return (await this._cmd('SCHED_ASSIGN', taskId, nodeId)) === '1';
  }

  async schedulerTaskDone(taskId) {
    return (await this._cmd('SCHED_TASK_DONE', taskId)) === '1';
  }

  async schedulerTaskFailed(taskId) {
    return (await this._cmd('SCHED_TASK_FAILED', taskId)) === '1';
  }

  async schedulerTasks() {
    const data = await this._cmd('SCHED_TASKS');
    if (!data) return [];
    return data
      .split(';')
      .filter(Boolean)
      .map((part) => {
        const [taskId, assignedNode, state, progress] = part.split(':');
        return {
          task_id: Number(taskId),
          assigned_node: Number(assignedNode),
          state: Number(state),
          progress: Number(progress),
        };
      });
  }

  async reduceAdd(dst, src) {
    if (dst.length !== src.length) throw new Error('shape mismatch');
    const data = await this._cmd('REDUCE_ADD', f32ToB64(dst), f32ToB64(src));
    return b64ToF32(data);
  }

  async sgdUpdate(param, grad, lr) {
    if (param.length !== grad.length) throw new Error('shape mismatch');
    const data = await this._cmd(
      'SGD_UPDATE',
      f32ToB64(param),
      f32ToB64(grad),
      Number(lr),
    );
    return b64ToF32(data);
  }

  async tokenFingerprint(token) {
    return this._cmd('TOKEN_FP', encArg(token));
  }

  async close() {
    if (this._exited) return;
    try {
      await Promise.race([
        this._cmd('QUIT'),
        new Promise((resolve) => setTimeout(resolve, 1500)),
      ]);
    } catch {
      // 忽略退出阶段错误
    }
    try {
      this.proc.stdin.end();
    } catch {
      // 忽略
    }
    if (!this._exited) {
      try {
        this.proc.kill();
      } catch {
        // 忽略
      }
    }
    this._exited = true;
  }
}

module.exports = {
  MSG,
  CoreBridge,
  findBridge,
  encArg,
  decArg,
  binArg,
  f32ToB64,
  b64ToF32,
};
