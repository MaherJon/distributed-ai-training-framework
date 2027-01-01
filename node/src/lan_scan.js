'use strict';

// 局域网设备发现：为子端部署找出“真正的目标设备”。
// 只做“可部署性”判断，不执行任何远程操作：
//   1. 以本机 IPv4 推导 /24 网段（也可手动指定 CIDR）；
//   2. 并发 ICMP 探测在线主机（无 ping 时回退 TCP 探测）；
//   3. 用邻居表（ARP）补 MAC、按 OUI 推断厂商，反向 DNS / NetBIOS 取主机名；
//   4. 探测常见远程管理端口（SSH / SMB / RDP / WinRM / VNC / 打印机）以及 MAHE 端口；
//   5. 给每台主机归类（电脑 / NAS / 打印机 / 路由器 / 手机 / IoT），并标记是否候选。

const os = require('node:os');
const dns = require('node:dns');
const net = require('node:net');
const { execFile } = require('node:child_process');

const IS_WIN = process.platform === 'win32';
const IS_MAC = process.platform === 'darwin';

const SSH_PORT = 22;
const SMB_PORT = 445;
const NETBIOS_PORT = 139;
const RDP_PORT = 3389;
const WINRM_PORT = 5985;
const AFP_PORT = 548;
const VNC_PORT = 5900;
const PRINT_PORT = 9100;
const MAHE_PORT = 47820;

const PROBE_PORTS = [
  SSH_PORT,
  SMB_PORT,
  NETBIOS_PORT,
  RDP_PORT,
  WINRM_PORT,
  AFP_PORT,
  VNC_PORT,
  PRINT_PORT,
  MAHE_PORT,
];

const MAX_HOSTS = 1024;
const PING_WORKERS = 64;
const PROBE_WORKERS = 32;

// 常见厂商 OUI（前 3 字节）。这不是完整的 IEEE 数据库，只用于让设备更好辨认；
// 未命中时显示“厂商未知”，不影响扫描与部署。
const OUI = {
  // Apple
  '000393': 'Apple', '000A27': 'Apple', '000D93': 'Apple', '001B63': 'Apple',
  '001EC2': 'Apple', '002312': 'Apple', '002500': 'Apple', '002608': 'Apple',
  '3C0754': 'Apple', '6C709F': 'Apple', '8C8590': 'Apple', 'ACBC32': 'Apple',
  'B8E856': 'Apple', 'D0E140': 'Apple', 'F01898': 'Apple', 'F0DBE2': 'Apple',
  '78CA39': 'Apple', '7CD1C3': 'Apple',
  // Dell
  '001422': 'Dell', '001C23': 'Dell', '00219B': 'Dell', '180373': 'Dell',
  '24B6FD': 'Dell', '44A842': 'Dell', '544E90': 'Dell', '782BCB': 'Dell',
  'B82A72': 'Dell', 'BC305B': 'Dell', 'D4BED9': 'Dell', '149182': 'Dell',
  // HP
  '001B78': 'HP', '00215A': 'HP', '0025B3': 'HP', '3C4A92': 'HP',
  '3CD92B': 'HP', '40A8F0': 'HP', '9457A5': 'HP', 'A0481C': 'HP',
  'B05ADA': 'HP', 'D89D67': 'HP', 'EC8EB5': 'HP', '9C8E99': 'HP',
  // Lenovo
  '0012FE': 'Lenovo', '001E37': 'Lenovo', '28D244': 'Lenovo',
  '309C23': 'Lenovo', '54EE75': 'Lenovo', '68F728': 'Lenovo',
  '98FA9B': 'Lenovo', 'C85B76': 'Lenovo', '6025B3': 'Lenovo',
  // Intel
  '001B21': 'Intel', '001E64': 'Intel', '0024D7': 'Intel', '3C970E': 'Intel',
  '448500': 'Intel', '7C7A91': 'Intel', '8086F2': 'Intel', 'B4D5BD': 'Intel',
  // ASUS
  '001BFC': 'ASUS', '00248C': 'ASUS', '04D4C4': 'ASUS', '1C872C': 'ASUS',
  '2C56DC': 'ASUS', '50465D': 'ASUS', '704D7B': 'ASUS', '9C5C8E': 'ASUS',
  'AC220B': 'ASUS', 'D017C2': 'ASUS',
  // Gigabyte / 主板整机
  '001A4D': 'Gigabyte', '1C1B0D': 'Gigabyte', '408D5C': 'Gigabyte',
  '74D435': 'Gigabyte', '94DE80': 'Gigabyte', 'B42E99': 'Gigabyte',
  // 虚拟机 / 容器
  '000569': 'VMware', '000C29': 'VMware', '001C14': 'VMware',
  '005056': 'VMware', '080027': 'VirtualBox', '00155D': 'Hyper-V',
  '00163E': 'Xen', '525400': 'QEMU',
  // 单板机 / IoT
  'B827EB': 'Raspberry Pi', 'DCA632': 'Raspberry Pi',
  'E45F01': 'Raspberry Pi', '2CCF67': 'Raspberry Pi',
  '240AC4': 'Espressif', '2462AB': 'Espressif', '30AEA4': 'Espressif',
  '5CCF7F': 'Espressif', '84CCA8': 'Espressif',
  // 网络设备
  '001D0F': 'TP-Link', '14CC20': 'TP-Link', '50C7BF': 'TP-Link',
  'A42BB0': 'TP-Link', 'C025E9': 'TP-Link', 'EC086B': 'TP-Link',
  'F4F26D': 'TP-Link', '98DAC4': 'TP-Link',
  '00146C': 'Netgear', '204E7F': 'Netgear', 'A040A0': 'Netgear',
  '9C3DCF': 'Netgear', 'C40415': 'Netgear',
  '001B11': 'D-Link', '1C7EE5': 'D-Link', '78321B': 'D-Link',
  '0022B0': 'D-Link', '14D64D': 'D-Link',
  'C83A35': 'Tenda', 'D83214': 'Tenda', '0023CD': 'Tenda',
  '000C42': 'MikroTik', '2CC81B': 'MikroTik', '488F5A': 'MikroTik',
  '00156D': 'Ubiquiti', '245A4C': 'Ubiquiti', '788A20': 'Ubiquiti',
  'F09FC2': 'Ubiquiti', '44D9E7': 'Ubiquiti', '802AA8': 'Ubiquiti',
  '001AA1': 'Cisco', '001B54': 'Cisco', '2C3F38': 'Cisco',
  '706BB9': 'Cisco', '00170F': 'Cisco', '002155': 'Cisco',
  '000B86': 'Aruba', '6CF37F': 'Aruba', '94B40F': 'Aruba',
  '001349': 'Zyxel', '5CF4AB': 'Zyxel', '002389': 'H3C', '3CE5A6': 'H3C',
  // 手机 / 平板
  '009EC8': 'Xiaomi', '286C07': 'Xiaomi', '34CE00': 'Xiaomi',
  '508F4C': 'Xiaomi', '64B473': 'Xiaomi', '7811DC': 'Xiaomi',
  '8CBEBE': 'Xiaomi', 'F0B429': 'Xiaomi', '50EC50': 'Xiaomi',
  '00E0FC': 'Huawei', '286ED4': 'Huawei', '4846FB': 'Huawei',
  '5C7D5E': 'Huawei', '70723C': 'Huawei', '80B686': 'Huawei',
  '9CB2B2': 'Huawei',
  '0012FB': 'Samsung', '001599': 'Samsung', '001D25': 'Samsung',
  '342387': 'Samsung', '5C0A5B': 'Samsung', '781FDB': 'Samsung',
  '8C7712': 'Samsung', 'A00798': 'Samsung', 'C81479': 'Samsung',
  '3C5AB4': 'Google', '546009': 'Google', 'F4F5D8': 'Google',
  '94EB2C': 'Google',
  // NAS / 打印机 / 电视盒子
  '001132': 'Synology', '9009D0': 'Synology', '00089B': 'QNAP',
  '245EBE': 'QNAP',
  '000085': 'Canon', '001E8F': 'Canon', '2C9EFC': 'Canon',
  'F48139': 'Canon', '88FB5B': 'Canon',
  '000048': 'Epson', '080037': 'Epson', '64EB8C': 'Epson',
  'A4EE57': 'Epson',
  '008077': 'Brother', '30055C': 'Brother', 'B42200': 'Brother',
  '3C2AF4': 'Brother',
  '0000AA': 'Xerox', '001BA9': 'Xerox',
  '000074': 'Ricoh', '002673': 'Ricoh', '58B961': 'Ricoh',
  '44650D': 'Amazon', '6837E9': 'Amazon', '74C246': 'Amazon',
  'FC65DE': 'Amazon',
  '000E58': 'Sonos', '5CAAFD': 'Sonos', '7828CA': 'Sonos',
};

const NETWORK_VENDORS = new Set([
  'TP-Link', 'Netgear', 'D-Link', 'Tenda', 'MikroTik',
  'Ubiquiti', 'Cisco', 'Aruba', 'Zyxel', 'H3C',
]);
const PRINTER_VENDORS = new Set(['Canon', 'Epson', 'Brother', 'Xerox', 'Ricoh']);
const NAS_VENDORS = new Set(['Synology', 'QNAP']);
const PHONE_VENDORS = new Set(['Apple', 'Samsung', 'Xiaomi', 'Huawei', 'Google']);
const TV_VENDORS = new Set(['Amazon', 'Roku', 'LG', 'Sony', 'TCL', 'Hisense']);
const IOT_VENDORS = new Set(['Espressif', 'Raspberry Pi', 'Sonos']);
const PC_VENDORS = new Set([
  'Dell', 'HP', 'Lenovo', 'ASUS', 'Gigabyte', 'Intel', 'Apple',
  'Samsung', 'Microsoft', 'Toshiba', 'Fujitsu', 'Acer', 'VMware',
  'VirtualBox', 'Hyper-V', 'Xen', 'QEMU',
]);

const ROUTER_NAME_RE = /(router|gateway|^gw[-_]?|accesspoint|^ap[-_]|switch|modem|firewall|openwrt|unifi|udm|mesh)/i;
const NAS_NAME_RE = /(nas|diskstation|synology|qnap|fileserver)/i;
const PRINTER_NAME_RE = /(print|canon|epson|brother|xerox|ricoh|hp[-_]?[0-9a-f]{4})/i;
const MAC_RE = /(?:[0-9a-fA-F]{1,2}[:-]){5}[0-9a-fA-F]{1,2}/;

// ---------------------------------------------------------------------------
// 网络基础
// ---------------------------------------------------------------------------

function isValidIpv4(ip) {
  const parts = String(ip).split('.');
  if (parts.length !== 4) return false;
  return parts.every((p) => /^\d{1,3}$/.test(p) && Number(p) <= 255);
}

function ipToInt(ip) {
  const p = ip.split('.').map(Number);
  return (((p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]) >>> 0);
}

function intToIp(n) {
  return [
    (n >>> 24) & 255,
    (n >>> 16) & 255,
    (n >>> 8) & 255,
    n & 255,
  ].join('.');
}

function isPrivateIp(ip) {
  if (!isValidIpv4(ip)) return false;
  const n = ipToInt(ip);
  const first = n >>> 24;
  const second = (n >>> 16) & 255;
  if (first === 10) return true;
  if (first === 172 && second >= 16 && second <= 31) return true;
  if (first === 192 && second === 168) return true;
  return false;
}

function parseCidr(spec) {
  const parts = String(spec).split('/');
  const ip = parts[0];
  if (!isValidIpv4(ip)) throw new Error(`无效网段：${spec}`);
  const bits = parts.length > 1 ? Number(parts[1]) : 32;
  if (!Number.isInteger(bits) || bits < 0 || bits > 32) {
    throw new Error(`无效网段：${spec}`);
  }
  const mask = bits === 0 ? 0 : (0xffffffff << (32 - bits)) >>> 0;
  const ipInt = ipToInt(ip);
  const network = (ipInt & mask) >>> 0;
  const broadcast = (network | (~mask >>> 0)) >>> 0;
  return {
    spec: String(spec),
    bits,
    network,
    broadcast,
    size: 2 ** (32 - bits),
  };
}

function networkHosts(net) {
  if (net.bits === 32) return [intToIp(net.network)];
  if (net.bits === 31) return [intToIp(net.network), intToIp(net.broadcast)];
  const out = [];
  for (let n = net.network + 1; n < net.broadcast; n++) out.push(intToIp(n));
  return out;
}

function localIpv4Addresses() {
  const out = [];
  const ifaces = os.networkInterfaces();
  for (const list of Object.values(ifaces)) {
    for (const info of list || []) {
      if (info.family === 'IPv4' || info.family === 4) {
        const ip = info.address;
        if (isPrivateIp(ip) && !out.includes(ip)) out.push(ip);
      }
    }
  }
  return out;
}

function localNetworks(prefix = 24) {
  const nets = [];
  for (const ip of localIpv4Addresses()) {
    const net = parseCidr(`${ip}/${prefix}`);
    if (!nets.some((n) => n.network === net.network && n.bits === net.bits)) {
      nets.push(net);
    }
  }
  return nets;
}

function runCmd(cmd, args, timeoutMs = 5000) {
  return new Promise((resolve) => {
    execFile(
      cmd,
      args,
      {
        timeout: timeoutMs,
        windowsHide: true,
        maxBuffer: 1024 * 1024,
        encoding: 'utf8',
      },
      (err, stdout, stderr) => {
        resolve({
          ok: !err,
          code: err && typeof err.code === 'number' ? err.code : 0,
          notFound: Boolean(err && err.code === 'ENOENT'),
          stdout: stdout || '',
          stderr: stderr || '',
        });
      },
    );
  });
}

function tcpProbe(ip, port, timeoutMs) {
  return new Promise((resolve) => {
    const socket = net.connect({ host: ip, port });
    let settled = false;
    const finish = (ok) => {
      if (settled) return;
      settled = true;
      socket.destroy();
      resolve(ok);
    };
    socket.setTimeout(timeoutMs, () => finish(false));
    socket.once('connect', () => finish(true));
    socket.once('error', () => finish(false));
  });
}

async function tcpAlive(ip, ports, timeoutSec = 0.4) {
  for (const port of ports) {
    if (await tcpProbe(ip, port, timeoutSec * 1000)) return true;
  }
  return false;
}

async function pingHost(ip, timeoutMs = 400) {
  const t0 = process.hrtime.bigint();
  let args;
  if (IS_WIN) args = ['-n', '1', '-w', String(timeoutMs), ip];
  else if (IS_MAC) args = ['-c', '1', '-W', String(timeoutMs), ip];
  else args = ['-c', '1', '-W', String(Math.max(1, Math.floor(timeoutMs / 1000))), ip];

  const res = await runCmd('ping', args, Math.max(1000, timeoutMs + 1000));
  let ok;
  if (res.notFound) {
    ok = await tcpAlive(ip, [SMB_PORT, SSH_PORT], timeoutMs / 1000);
  } else {
    ok = res.ok;
  }
  const dt = Number(process.hrtime.bigint() - t0) / 1e6;
  return [ok, Math.round(dt * 10) / 10];
}

async function probePorts(ip, ports, timeoutSec = 0.35) {
  const open = [];
  for (const port of ports) {
    if (await tcpProbe(ip, port, timeoutSec * 1000)) open.push(port);
  }
  return open;
}

function resolveName(ip, timeout = 1000) {
  return new Promise((resolve) => {
    let done = false;
    const timer = setTimeout(() => {
      if (!done) {
        done = true;
        resolve('');
      }
    }, timeout);
    dns.reverse(ip, (err, names) => {
      if (done) return;
      done = true;
      clearTimeout(timer);
      if (err || !names || !names.length) resolve('');
      else resolve(String(names[0]).split('.')[0]);
    });
  });
}

// ---------------------------------------------------------------------------
// 身份信息：MAC / 厂商 / NetBIOS
// ---------------------------------------------------------------------------

// 把 00-1A-2B-… / 0:1a:2b:… 统一成 00:1a:2b:…；无效返回空串。
function normalizeMac(raw) {
  const found = MAC_RE.exec(raw || '');
  if (!found) return '';
  const parts = found[0].split(/[:-]/);
  if (parts.length !== 6) return '';
  const octets = [];
  for (const p of parts) {
    const v = parseInt(p, 16);
    if (!Number.isFinite(v)) return '';
    octets.push(v);
  }
  if (octets.every((o) => o === 0) || octets.every((o) => o === 255)) return '';
  if (octets[0] & 1) return '';
  return octets.map((o) => o.toString(16).padStart(2, '0')).join(':');
}

function macVendor(mac) {
  const norm = normalizeMac(mac);
  if (!norm) return '';
  const key = norm.replace(/:/g, '').toUpperCase().slice(0, 6);
  return OUI[key] || '';
}

async function readArpTable() {
  const commands = IS_WIN
    ? [['arp', ['-a']]]
    : IS_MAC
      ? [['arp', ['-an']]]
      : [['ip', ['neigh']], ['arp', ['-an']]];
  const table = {};
  for (const [cmd, args] of commands) {
    const res = await runCmd(cmd, args, 5000);
    if (!res.ok) continue;
    for (const line of res.stdout.split(/\r?\n/)) {
      const ipMatch = line.match(/(\d{1,3}(?:\.\d{1,3}){3})/);
      const macMatch = MAC_RE.exec(line);
      if (!ipMatch || !macMatch) continue;
      const ip = ipMatch[1];
      if (table[ip]) continue;
      const mac = normalizeMac(macMatch[0]);
      if (mac) table[ip] = mac;
    }
    if (Object.keys(table).length) break;
  }
  return table;
}

// Windows 主机名（NetBIOS）。Linux/macOS 有 nmblookup 时也试一次。
async function netbiosName(ip, timeout = 1500) {
  const cmd = IS_WIN ? 'nbtstat' : 'nmblookup';
  const args = IS_WIN ? ['-A', ip] : ['-A', ip];
  const res = await runCmd(cmd, args, timeout * 1000);
  if (!res.ok) return '';
  for (const line of res.stdout.split(/\r?\n/)) {
    const m = line.match(/^\s*(\S+)\s+<00>\s+UNIQUE/i);
    if (m) {
      const name = m[1].trim();
      if (name && name !== '__MSBROWSE__') return name;
    }
  }
  return '';
}

// ---------------------------------------------------------------------------
// 归类与候选判断
// ---------------------------------------------------------------------------

function classify(openPorts) {
  const opened = new Set(openPorts);
  if (
    opened.has(SMB_PORT) ||
    opened.has(NETBIOS_PORT) ||
    opened.has(RDP_PORT) ||
    opened.has(WINRM_PORT)
  ) {
    return ['windows', 'Windows 主机'];
  }
  if (opened.has(AFP_PORT)) return ['macos', 'macOS 主机'];
  if (opened.has(SSH_PORT)) return ['linux', 'Linux / Unix 主机'];
  return ['unknown', '未知设备'];
}

// 推断设备类别，返回 [kind, 展示类型]。
function kindOf(vendor, hostname, netbios, ports) {
  const name = `${hostname || ''} ${netbios || ''}`.trim();
  const opened = new Set(ports || []);
  const hasWindowsMgmt =
    opened.has(SMB_PORT) ||
    opened.has(NETBIOS_PORT) ||
    opened.has(RDP_PORT) ||
    opened.has(WINRM_PORT);
  const hasMgmt =
    opened.has(SSH_PORT) ||
    opened.has(AFP_PORT) ||
    opened.has(VNC_PORT) ||
    hasWindowsMgmt;

  if (opened.has(PRINT_PORT)) return ['printer', '打印机'];
  if (PRINTER_VENDORS.has(vendor) && !hasWindowsMgmt) return ['printer', '打印机'];
  if (PRINTER_NAME_RE.test(name) && !hasMgmt) return ['printer', '打印机'];

  if (NETWORK_VENDORS.has(vendor) && !hasWindowsMgmt) return ['router', '路由器 / AP'];
  if (ROUTER_NAME_RE.test(name) && !hasMgmt) return ['router', '路由器 / AP'];

  if (NAS_VENDORS.has(vendor) || NAS_NAME_RE.test(name)) return ['nas', 'NAS / 存储'];

  if (!hasMgmt) {
    if (vendor === 'Apple') return ['apple', 'Apple 设备（Mac / iPhone）'];
    if (PHONE_VENDORS.has(vendor)) return ['phone', '手机 / 平板'];
    if (TV_VENDORS.has(vendor)) return ['tv', '电视 / 盒子'];
    if (IOT_VENDORS.has(vendor)) return ['iot', 'IoT 设备'];
    if (PC_VENDORS.has(vendor)) return ['computer', '电脑（管理端口未开放）'];
    return ['unknown', '未知设备'];
  }

  const [osKind, typeLabel] = classify(ports || []);
  return ['computer', typeLabel];
}

// 返回 [部署通道, 是否支持自动部署, 说明]。
function deployChannel(kind, openPorts) {
  if (!['computer', 'nas', 'unknown'].includes(kind)) {
    return ['none', false, '非训练目标（手机 / 打印机 / 路由器等）'];
  }
  const opened = new Set(openPorts || []);
  if (opened.has(SSH_PORT)) {
    return ['ssh', true, '开放 SSH，可自动拉取源码并编译'];
  }
  if (opened.has(WINRM_PORT)) {
    return ['winrm', false, '开放 WinRM，请使用手动部署脚本'];
  }
  if (opened.has(SMB_PORT) || opened.has(NETBIOS_PORT) || opened.has(RDP_PORT)) {
    return ['manual', false, '未开放 SSH，请使用手动部署脚本'];
  }
  return ['manual', false, '未发现远程管理通道，请使用手动部署'];
}

function candidate(kind, channel, deployable, mahe) {
  if (mahe || deployable) return true;
  if (channel === 'winrm') return true;
  return kind === 'computer' || kind === 'nas';
}

// 把探测到的原始信息整理成设备项（纯函数，便于测试）。
function describe(ip, opts = {}) {
  const latencyMs = Number(opts.latency_ms ?? opts.latencyMs ?? 0);
  const hostname = opts.hostname || '';
  const netbios = opts.netbios || '';
  const ports = [...new Set((opts.ports || []).map(Number).filter(Number.isInteger))].sort(
    (a, b) => a - b,
  );
  const mac = normalizeMac(opts.mac || '');
  const vendor = macVendor(mac);
  const [kind, typeLabel] = kindOf(vendor, hostname, netbios, ports);
  const [osKind] = classify(ports);
  let [channel, deployable, note] = deployChannel(kind, ports);
  const mahe = ports.includes(MAHE_PORT);
  const isCandidate = candidate(kind, channel, deployable, mahe);

  let name = hostname || netbios || '';
  if (!name && vendor) name = `${vendor} 设备`;
  if (!name) name = '未命名设备';

  if (mahe) {
    note = '已运行 MAHE（端口 47820），可直接入网';
  } else if (!['computer', 'nas', 'unknown'].includes(kind)) {
    note = `非训练目标：${typeLabel}`;
  }

  let reason = note;
  if (!isCandidate) reason = '无远程管理端口的非目标设备，默认隐藏';

  const d = new Date();
  const p = (n) => String(n).padStart(2, '0');
  return {
    ip,
    name,
    hostname,
    netbios,
    mac,
    vendor,
    os: osKind,
    type: typeLabel,
    kind,
    ports,
    channel,
    deployable,
    mahe,
    candidate: isCandidate,
    note,
    reason,
    latency_ms: latencyMs,
    scanned_at: `${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`,
  };
}

async function deviceFromHost(ip, latencyMs, arp) {
  const hostname = await resolveName(ip);
  const netbios = hostname ? '' : await netbiosName(ip);
  const ports = await probePorts(ip, PROBE_PORTS);
  return describe(ip, {
    latency_ms: latencyMs,
    hostname,
    netbios,
    mac: arp[ip] || '',
    ports,
  });
}

async function mapLimit(items, limit, fn) {
  const results = new Array(items.length);
  let next = 0;
  const worker = async () => {
    for (;;) {
      const i = next++;
      if (i >= items.length) return;
      results[i] = await fn(items[i], i);
    }
  };
  const count = Math.min(Math.max(1, limit), items.length);
  await Promise.all(Array.from({ length: count }, () => worker()));
  return results;
}

async function scanDevices(opts = {}) {
  const subnet = opts.subnet || null;
  const prefix = opts.prefix || 24;
  const onDevice = opts.onDevice || null;
  const onLog = opts.onLog || null;
  const log = (kind, text) => {
    if (onLog) onLog(kind, text);
  };

  let networks;
  if (subnet) {
    networks = [parseCidr(subnet)];
  } else {
    networks = localNetworks(prefix);
  }
  if (!networks.length) {
    throw new Error('无法确定本机局域网网段，请手动指定（如 192.168.1.0/24）');
  }

  const own = new Set(localIpv4Addresses());
  const hosts = [];
  for (const net of networks) {
    if (!isPrivateIp(intToIp(net.network))) {
      throw new Error(`仅允许扫描私有网段：${net.spec}`);
    }
    if (net.size > MAX_HOSTS) {
      throw new Error(`网段过大：${net.spec}（最多 ${MAX_HOSTS} 个地址）`);
    }
    for (const ip of networkHosts(net)) {
      if (!own.has(ip) && !hosts.includes(ip)) hosts.push(ip);
    }
  }

  log(
    'SCAN',
    `扫描网段 ${networks.map((n) => n.spec).join(', ')}，共 ${hosts.length} 个地址`,
  );

  let alive = [];
  const pingResults = await mapLimit(hosts, PING_WORKERS, (ip) => pingHost(ip));
  for (let i = 0; i < hosts.length; i++) {
    if (pingResults[i][0]) alive.push([hosts[i], pingResults[i][1]]);
  }

  if (!alive.length) {
    log('WARN', 'ICMP 无响应，回退 TCP 探测（445/22）…');
    const tcpResults = await mapLimit(hosts, PING_WORKERS, (ip) =>
      tcpAlive(ip, [SMB_PORT, SSH_PORT], 0.5),
    );
    alive = [];
    for (let i = 0; i < hosts.length; i++) {
      if (tcpResults[i]) alive.push([hosts[i], 0.0]);
    }
  }

  log('SCAN', `在线主机 ${alive.length} 台，读取邻居表并探测远程管理端口…`);

  const devices = [];
  if (!alive.length) {
    log('WARN', '未发现在线设备：请确认设备与 Master 处于同一局域网');
    return devices;
  }

  const arp = await readArpTable();
  if (Object.keys(arp).length) {
    log('SCAN', `邻居表：${Object.keys(arp).length} 条 MAC 记录`);
  }

  const results = await mapLimit(alive, PROBE_WORKERS, async ([ip, lat]) => {
    try {
      const dev = await deviceFromHost(ip, lat, arp);
      if (onDevice) onDevice(dev);
      return dev;
    } catch (err) {
      log('WARN', `${ip} 探测失败：${err.message}`);
      return null;
    }
  });
  for (const dev of results) if (dev) devices.push(dev);

  devices.sort((a, b) => ipToInt(a.ip) - ipToInt(b.ip));
  const ready = devices.filter((d) => d.deployable).length;
  const candidates = devices.filter((d) => d.candidate).length;
  const hidden = devices.length - candidates;
  log(
    'SCAN',
    `扫描完成：${candidates} 台候选设备（${ready} 台可自动部署）；另有 ${hidden} 台手机/打印机/路由器等非目标设备`,
  );
  return devices;
}

module.exports = {
  SSH_PORT,
  SMB_PORT,
  NETBIOS_PORT,
  RDP_PORT,
  WINRM_PORT,
  AFP_PORT,
  VNC_PORT,
  PRINT_PORT,
  MAHE_PORT,
  PROBE_PORTS,
  MAX_HOSTS,
  normalizeMac,
  macVendor,
  classify,
  kindOf,
  deployChannel,
  candidate,
  describe,
  localIpv4Addresses,
  localNetworks,
  parseCidr,
  ipToInt,
  intToIp,
  isPrivateIp,
  isValidIpv4,
  pingHost,
  probePorts,
  resolveName,
  netbiosName,
  readArpTable,
  scanDevices,
};
