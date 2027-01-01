// MAHE C++ 核心 ↔ Node.js 桥接进程。
//
// 设计：C++ 核心（transport / discovery / scheduler / kernel）保持不变，
// 通过 stdin/stdout 的行协议暴露给 Node.js 控制面，避免引入 node-gyp / N-API
// 构建依赖。每条命令一行，空白分隔；二进制负载与字符串用 Base64 编码
// （空值用 "-" 占位，保证参数个数固定）。
//
//   命令：  <id> <CMD> [args...]
//   应答：  OK <id> [data]   /   ERR <id> <base64(message)>
//   事件：  EV MSG  <node_id> <type> <flags> <request_id> <payload_b64>
//          EV JOIN <id> <addr_b64> <name_b64> <cores> <mem_mb> <avx2> <score>
//          EV DEAD <id> <addr_b64> <name_b64> <cores> <mem_mb> <avx2> <score>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "mahe/kernel.hpp"
#include "mahe/node.hpp"

namespace {

std::mutex g_out_mtx;

void write_line(const std::string& line) {
  std::lock_guard<std::mutex> lk(g_out_mtx);
  std::cout << line << '\n' << std::flush;
}

const char kB64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string b64_encode(const void* data, size_t len) {
  const unsigned char* p = static_cast<const unsigned char*>(data);
  std::string out;
  out.reserve((len + 2) / 3 * 4);
  size_t i = 0;
  while (i + 3 <= len) {
    uint32_t v = (uint32_t(p[i]) << 16) | (uint32_t(p[i + 1]) << 8) |
                 uint32_t(p[i + 2]);
    out.push_back(kB64[(v >> 18) & 63]);
    out.push_back(kB64[(v >> 12) & 63]);
    out.push_back(kB64[(v >> 6) & 63]);
    out.push_back(kB64[v & 63]);
    i += 3;
  }
  size_t rem = len - i;
  if (rem == 1) {
    uint32_t v = uint32_t(p[i]) << 16;
    out.push_back(kB64[(v >> 18) & 63]);
    out.push_back(kB64[(v >> 12) & 63]);
    out.push_back('=');
    out.push_back('=');
  } else if (rem == 2) {
    uint32_t v = (uint32_t(p[i]) << 16) | (uint32_t(p[i + 1]) << 8);
    out.push_back(kB64[(v >> 18) & 63]);
    out.push_back(kB64[(v >> 12) & 63]);
    out.push_back(kB64[(v >> 6) & 63]);
    out.push_back('=');
  }
  return out;
}

bool b64_decode(const std::string& in, std::string& out) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    if (c == '=') return 0;
    return -1;
  };
  out.clear();
  if (in.empty()) return true;
  if (in.size() % 4 != 0) return false;
  out.reserve(in.size() / 4 * 3);
  for (size_t i = 0; i < in.size(); i += 4) {
    int a = val(in[i]), b = val(in[i + 1]), c = val(in[i + 2]), d = val(in[i + 3]);
    if (a < 0 || b < 0 || c < 0 || d < 0) return false;
    uint32_t v = (uint32_t(a) << 18) | (uint32_t(b) << 12) |
                 (uint32_t(c) << 6) | uint32_t(d);
    out.push_back(static_cast<char>((v >> 16) & 0xFF));
    if (in[i + 2] != '=') out.push_back(static_cast<char>((v >> 8) & 0xFF));
    if (in[i + 3] != '=') out.push_back(static_cast<char>(v & 0xFF));
  }
  return true;
}

std::string b64_str(const std::string& s) {
  return b64_encode(s.data(), s.size());
}

// 命令行参数解码：'-' 代表空串
std::string dec_arg(const std::string& tok) {
  if (tok == "-") return "";
  std::string out;
  if (!b64_decode(tok, out)) throw std::runtime_error("bad base64 argument");
  return out;
}

uint32_t to_u32(const std::string& s) {
  return static_cast<uint32_t>(std::stoul(s));
}
uint8_t to_u8(const std::string& s) {
  return static_cast<uint8_t>(std::stoul(s));
}
double to_f64(const std::string& s) { return std::stod(s); }

std::string node_line(const char* kind, const mahe::NodeInfo& n) {
  std::ostringstream os;
  os << "EV " << kind << ' ' << n.id << ' ' << b64_str(n.addr) << ' '
     << b64_str(n.name) << ' ' << n.cores << ' ' << n.mem_mb << ' '
     << (n.has_avx2 ? 1 : 0) << ' ' << std::setprecision(17) << n.score;
  return os.str();
}

std::vector<float> decode_f32(const std::string& b64) {
  std::string raw;
  if (!b64_decode(b64, raw)) throw std::runtime_error("bad base64 buffer");
  if (raw.size() % 4 != 0) throw std::runtime_error("buffer size not multiple of 4");
  std::vector<float> out(raw.size() / 4);
  if (!raw.empty()) std::memcpy(out.data(), raw.data(), raw.size());
  return out;
}

std::string encode_f32(const std::vector<float>& v) {
  return b64_encode(v.data(), v.size() * sizeof(float));
}

} // namespace

int main() {
  std::ios::sync_with_stdio(false);
  std::cin.tie(nullptr);

  mahe::CoreNode core;

  core.set_message_handler([](uint32_t node_id, const mahe::Message& msg) {
    std::ostringstream os;
    os << "EV MSG " << node_id << ' ' << static_cast<unsigned>(msg.type) << ' '
       << static_cast<unsigned>(msg.flags) << ' ' << msg.request_id << ' '
       << b64_encode(msg.payload.data(), msg.payload.size());
    write_line(os.str());
  });

  std::string line;
  while (std::getline(std::cin, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;

    std::istringstream is(line);
    std::string id, cmd;
    if (!(is >> id >> cmd)) continue;
    std::vector<std::string> args;
    std::string tok;
    while (is >> tok) args.push_back(tok);

    auto ok = [&](const std::string& data = std::string()) {
      write_line(data.empty() ? ("OK " + id) : ("OK " + id + " " + data));
    };
    auto ok_bool = [&](bool b) { ok(b ? "1" : "0"); };
    auto err = [&](const std::string& msg) {
      write_line("ERR " + id + " " + b64_str(msg));
    };

    try {
      if (cmd == "PING") {
        ok("pong");
      } else if (cmd == "KERNEL_IMPL") {
        ok(mahe::kernel::active_impl());
      } else if (cmd == "START_MASTER") {
        mahe::MasterConfig mc;
        mc.cluster_name = dec_arg(args.at(0));
        mc.token = dec_arg(args.at(1));
        mc.tcp_port = static_cast<uint16_t>(to_u32(args.at(2)));
        mc.udp_port = static_cast<uint16_t>(to_u32(args.at(3)));
        mc.enable_beacon = to_u32(args.at(4)) != 0;
        mc.heartbeat_timeout_ms = static_cast<uint64_t>(to_u32(args.at(5)));
        bool started = core.start_master(mc);
        if (started) {
          core.set_on_node_join([](const mahe::NodeInfo& n) {
            write_line(node_line("JOIN", n));
          });
          core.set_on_node_dead([](const mahe::NodeInfo& n) {
            write_line(node_line("DEAD", n));
          });
        }
        ok_bool(started);
      } else if (cmd == "START_WORKER") {
        mahe::WorkerConfig wc;
        wc.node_name = dec_arg(args.at(0));
        wc.token = dec_arg(args.at(1));
        wc.master_host = dec_arg(args.at(2));
        wc.master_port = static_cast<uint16_t>(to_u32(args.at(3)));
        wc.udp_port = static_cast<uint16_t>(to_u32(args.at(4)));
        wc.score = to_f64(args.at(5));
        wc.heartbeat_ms = static_cast<uint64_t>(to_u32(args.at(6)));
        wc.discovery_timeout_ms = to_u32(args.at(7));
        ok_bool(core.start_worker(wc));
      } else if (cmd == "STOP") {
        core.stop();
        ok();
      } else if (cmd == "IS_RUNNING") {
        ok_bool(core.is_running());
      } else if (cmd == "IS_MASTER") {
        ok_bool(core.is_master());
      } else if (cmd == "SELF_ID") {
        ok(std::to_string(core.self_id()));
      } else if (cmd == "SEND") {
        uint32_t nid = to_u32(args.at(0));
        mahe::Message m{static_cast<mahe::MsgType>(to_u8(args.at(1))),
                        to_u8(args.at(2)), to_u32(args.at(3)),
                        dec_arg(args.at(4))};
        ok_bool(core.send_to(nid, m));
      } else if (cmd == "BROADCAST") {
        mahe::Message m{static_cast<mahe::MsgType>(to_u8(args.at(0))),
                        to_u8(args.at(1)), to_u32(args.at(2)),
                        dec_arg(args.at(3))};
        core.broadcast(m);
        ok();
      } else if (cmd == "SEND_MASTER") {
        mahe::Message m{static_cast<mahe::MsgType>(to_u8(args.at(0))),
                        to_u8(args.at(1)), to_u32(args.at(2)),
                        dec_arg(args.at(3))};
        ok_bool(core.send_to_master(m));
      } else if (cmd == "REPORT_PROGRESS") {
        core.report_progress(to_f64(args.at(0)));
        ok();
      } else if (cmd == "SCHED_NODES") {
        auto nodes = core.scheduler().nodes();
        std::ostringstream os;
        for (size_t i = 0; i < nodes.size(); ++i) {
          const auto& n = nodes[i];
          if (i) os << ';';
          os << n.id << ',' << b64_str(n.addr) << ',' << b64_str(n.name) << ','
             << n.cores << ',' << n.mem_mb << ',' << (n.has_avx2 ? 1 : 0) << ','
             << std::setprecision(17) << n.score << ',' << (n.alive ? 1 : 0);
        }
        ok(os.str());
      } else if (cmd == "SCHED_ALIVE") {
        ok(std::to_string(core.scheduler().alive_count()));
      } else if (cmd == "SCHED_REMOVE") {
        core.scheduler().remove_node(to_u32(args.at(0)));
        ok();
      } else if (cmd == "SCHED_SPLIT") {
        auto split = core.scheduler().weighted_split(std::stoull(args.at(0)));
        std::ostringstream os;
        bool first = true;
        for (auto& [nid, sz] : split) {
          if (!first) os << ';';
          first = false;
          os << nid << ':' << sz;
        }
        ok(os.str());
      } else if (cmd == "SCHED_CREATE_TASK") {
        ok(std::to_string(core.scheduler().create_task()));
      } else if (cmd == "SCHED_ASSIGN") {
        ok_bool(core.scheduler().assign_task(to_u32(args.at(0)),
                                             to_u32(args.at(1))));
      } else if (cmd == "SCHED_TASK_DONE") {
        ok_bool(core.scheduler().task_done(to_u32(args.at(0))));
      } else if (cmd == "SCHED_TASK_FAILED") {
        ok_bool(core.scheduler().task_failed(to_u32(args.at(0))));
      } else if (cmd == "SCHED_TASKS") {
        auto tasks = core.scheduler().tasks();
        std::ostringstream os;
        for (size_t i = 0; i < tasks.size(); ++i) {
          const auto& t = tasks[i];
          if (i) os << ';';
          os << t.task_id << ':' << t.assigned_node << ':'
             << static_cast<int>(t.state) << ':' << std::setprecision(17)
             << t.progress;
        }
        ok(os.str());
      } else if (cmd == "REDUCE_ADD") {
        auto dst = decode_f32(args.at(0));
        auto src = decode_f32(args.at(1));
        if (dst.size() != src.size()) throw std::runtime_error("shape mismatch");
        mahe::kernel::reduce_add_f32(dst.data(), src.data(), dst.size());
        ok(encode_f32(dst));
      } else if (cmd == "SGD_UPDATE") {
        auto param = decode_f32(args.at(0));
        auto grad = decode_f32(args.at(1));
        float lr = static_cast<float>(to_f64(args.at(2)));
        if (param.size() != grad.size()) throw std::runtime_error("shape mismatch");
        mahe::kernel::sgd_update_f32(param.data(), grad.data(), lr,
                                     param.size());
        ok(encode_f32(param));
      } else if (cmd == "TOKEN_FP") {
        ok(mahe::token_fingerprint(dec_arg(args.at(0))));
      } else if (cmd == "QUIT" || cmd == "EXIT") {
        core.stop();
        ok();
        break;
      } else {
        err("unknown command: " + cmd);
      }
    } catch (const std::exception& e) {
      err(e.what());
    }
  }

  core.stop();
  return 0;
}
