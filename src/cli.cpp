#include "cli.hpp"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>

#include "agent.hpp"
#include "auto_deploy.hpp"
#include "community.hpp"
#include "data.hpp"
#include "deployer.hpp"
#include "logger.hpp"
#include "master.hpp"
#include "mahe/kernel.hpp"
#include "mahe/node.hpp"
#include "util.hpp"
#include "worker.hpp"

namespace mahe {

namespace {

std::mutex g_out_mtx;

void out_raw(const std::string& text) {
  std::lock_guard<std::mutex> lk(g_out_mtx);
  std::cout << text;
  std::cout.flush();
}

void out_line(const std::string& line) {
  std::lock_guard<std::mutex> lk(g_out_mtx);
  std::cout << line << '\n';
  std::cout.flush();
}

int int_opt(const Opts& opts, const std::string& key, int def) {
  if (!opts.has(key)) return def;
  std::string v = trim(opts.get(key));
  if (v.empty()) return def;
  char* end = nullptr;
  long n = std::strtol(v.c_str(), &end, 10);
  if (!end || *end != '\0') return def;
  return static_cast<int>(n);
}

double float_opt(const Opts& opts, const std::string& key, double def) {
  if (!opts.has(key)) return def;
  std::string v = trim(opts.get(key));
  if (v.empty()) return def;
  char* end = nullptr;
  double n = std::strtod(v.c_str(), &end);
  if (!end || *end != '\0') return def;
  return n;
}

std::string token_of(const Opts& opts) {
  std::string t = opts.get("token", "");
  return t.empty() ? std::string(DEFAULT_TOKEN) : t;
}

bool is_yes(const std::string& answer) {
  std::string a = to_lower(trim(answer));
  return a == "y" || a == "yes";
}

size_t utf8_len(const std::string& s) {
  size_t n = 0;
  for (unsigned char c : s)
    if ((c & 0xC0) != 0x80) ++n;
  return n;
}

std::string pad_text(const std::string& text, size_t width) {
  size_t len = utf8_len(text);
  if (len >= width) return text;
  return text + std::string(width - len, ' ');
}

std::string master_host_for(const Opts& opts) {
  std::string adv = opts.get("advertise-host", "");
  if (!adv.empty()) return adv;
  auto ips = local_ipv4_addresses();
  return ips.empty() ? "127.0.0.1" : ips[0];
}

DeployConfig deploy_config_for(const Opts& opts) {
  DeployConfig cfg;
  cfg.master_host = master_host_for(opts);
  cfg.master_port = int_opt(opts, "tcp-port", TCP_PORT);
  cfg.token = token_of(opts);
  cfg.hidden = int_opt(opts, "hidden", 32);
  return cfg;
}

std::string default_model_path() {
  std::error_code ec;
  std::filesystem::path cwd = std::filesystem::current_path(ec);
  return (cwd / "checkpoints" / "mahe_model.npz").string();
}

const std::set<std::string>& value_opts() {
  static const std::set<std::string> k = {
      "role", "master", "master-port", "name", "cluster-name", "token",
      "tcp-port", "udp-port", "advertise-host", "subnet", "repo", "branch",
      "community", "dataset", "rounds", "k-steps", "batch", "lr", "hidden",
      "min-workers", "wait-timeout", "join-timeout", "ckpt", "user", "key",
      "host", "script", "output", "text"};
  return k;
}

}  // namespace

std::string Opts::get(const std::string& key, const std::string& def) const {
  auto it = values.find(key);
  return it == values.end() ? def : it->second;
}

Opts parse_args(const std::vector<std::string>& argv) {
  Opts opts;
  for (size_t i = 0; i < argv.size(); ++i) {
    const std::string& a = argv[i];
    if (a == "-t") {
      opts.flags.insert("test");
      continue;
    }
    if (a == "-v") {
      opts.flags.insert("version");
      continue;
    }
    if (a == "-h") {
      opts.flags.insert("help");
      continue;
    }
    if (starts_with(a, "--")) {
      size_t eq = a.find('=');
      if (eq != std::string::npos) {
        opts.values[a.substr(2, eq - 2)] = a.substr(eq + 1);
        continue;
      }
      std::string key = a.substr(2);
      if (value_opts().count(key)) {
        if (i + 1 >= argv.size())
          throw std::runtime_error("选项 --" + key + " 缺少参数值");
        opts.values[key] = argv[++i];
      } else {
        opts.flags.insert(key);
      }
      continue;
    }
    if (a.size() > 1 && a[0] == '-') {
      opts.flags.insert(a.substr(1));
      continue;
    }
    opts.pos.push_back(a);
  }
  return opts;
}

Settings base_settings(const Opts& opts) {
  Settings s;
  std::string ds = opts.get("dataset", "");
  DatasetSpec spec = normalize_spec(ds);
  s.dataset = spec.id;
  s.dataset_name = spec.name;
  s.model_path = opts.has("ckpt") ? opts.get("ckpt") : default_model_path();
  s.rounds = int_opt(opts, "rounds", 20);
  s.k_steps = int_opt(opts, "k-steps", 20);
  s.batch = int_opt(opts, "batch", 64);
  s.lr = float_opt(opts, "lr", 0.5);
  s.min_workers = int_opt(opts, "min-workers", 1);
  s.hidden = int_opt(opts, "hidden", 32);
  return s;
}

std::string validate_settings(const Settings& s) {
  struct Limit {
    const char* key;
    double value;
    double lo, hi;
  };
  Limit limits[] = {
      {"rounds", static_cast<double>(s.rounds), 1, 2000},
      {"k_steps", static_cast<double>(s.k_steps), 1, 20000},
      {"batch", static_cast<double>(s.batch), 1, 8192},
      {"lr", s.lr, 1e-4, 10.0},
      {"min_workers", static_cast<double>(s.min_workers), 1, 128},
  };
  for (const auto& l : limits) {
    if (l.value < l.lo || l.value > l.hi)
      return fmt("%s 需在 %.15g ~ %.15g 之间", l.key, l.lo, l.hi);
  }
  try {
    normalize_spec(s.dataset);
  } catch (const std::exception& e) {
    return std::string("数据集无效：") + e.what();
  }
  if (trim(s.model_path).empty()) return "模型保存路径不能为空";
  return "";
}

bool auto_deploy_enabled(const Opts& opts) {
  if (opts.flag("no-auto-deploy")) return false;
  if (opts.flag("auto-deploy")) return true;
  return !opts.flag("test");
}

std::vector<std::string> format_device_table(const std::vector<Device>& devices) {
  std::vector<std::string> lines;
  lines.push_back(
      "序号  主机名 / 类型                 IP              厂商        MAC                "
      " 通道    说明");
  lines.push_back(
      "────  ────────────────────────────  ───────────────  ──────────  "
      "─────────────────  ──────  ────────────");
  for (size_t i = 0; i < devices.size(); ++i) {
    const Device& d = devices[i];
    std::string name_type = d.name + " / " + d.type;
    std::string vendor = d.vendor.empty() ? "未知" : d.vendor;
    std::string mac = d.mac.empty() ? "-" : d.mac;
    lines.push_back(fmt("%2zu    ", i + 1) + pad_text(name_type, 28) + "  " +
                    pad_text(d.ip, 15) + "  " + pad_text(vendor, 10) + "  " +
                    pad_text(mac, 17) + "  " + pad_text(d.channel, 6) + "  " +
                    d.note);
  }
  return lines;
}

std::string help_text() {
  return std::string("分布式 AI 训练框架（MAHE · C++17 / 汇编原生单二进制，零运行时依赖）\n"
                     "\n"
                     "用法：\n"
                     "  mahe [console] [选项]             交互式控制台（默认）\n"
                     "  mahe train [选项]                 无界面 Master：等待 Worker 并开始训练\n"
                     "  mahe worker [选项]                作为子端 Worker 入网（唯一需要部署的文件）\n"
                     "  mahe scan [--subnet CIDR] [--all] 扫描局域网设备（默认只显示候选设备）\n"
                     "  mahe deploy --host <IP>           通过 SSH 推送本机二进制并启动 Worker\n"
                     "  mahe deploy --script posix|windows [--output 文件]\n"
                     "                                    生成手动部署脚本\n"
                     "  mahe datasets [--community URL]   查看内置 / 社区数据集目录\n"
                     "  mahe ask \"问题\"                   智能助手（需 DEEPSEEK_API_KEY）\n"
                     "  mahe version                      显示版本\n"
                     "  mahe help                         显示帮助\n"
                     "\n"
                     "常用选项：\n"
                     "  --role master|worker|demo         兼容旧用法（等价于对应子命令 / --test）\n"
                     "  -t, --test                        自测：拉起 2 个本地 Worker 并自动开始训练\n"
                     "  --dataset <id>                    数据集 id（默认 builtin:spiral3）\n"
                     "  --rounds <n> --k-steps <n> --batch <n> --lr <f> --hidden <n>\n"
                     "  --min-workers <n>                 开始训练前等待的最少 Worker 数（默认 1）\n"
                     "  --ckpt <path>                     模型保存路径（默认 checkpoints/mahe_model.npz）\n"
                     "  --token <token>                   集群令牌（默认 mahe-demo-token，真实部署请替换）\n"
                     "  --cluster-name <name>             集群名（默认 mahe-demo）\n"
                     "  --tcp-port <n> --udp-port <n>     Master 端口（默认 47820 / 47821）\n"
                     "  --master <IP> --master-port <n>   Worker 直连 Master（省略 --master 则 UDP 自动发现）\n"
                     "  --name <name>                     Worker 名称\n"
                     "  --advertise-host <IP>             告知子端的 Master 地址（默认取本机局域网 IP）\n"
                     "  --subnet <CIDR>                   扫描网段（默认按本机 IPv4 推导 /24）\n"
                     "  --all                             扫描时显示全部在线主机\n"
                     "  --community <base>                社区数据集目录地址（或 MAHE_COMMUNITY_URL）\n"
                     "  --user <user> --key <path>        SSH 部署用户名与私钥\n"
                     "  --wait-timeout <s>                等待 Worker 入网的最长秒数（默认 300）\n"
                     "  --auto-deploy / --no-auto-deploy  开始训练前自动检测并部署合格设备（默认开启，--test 除外）\n"
                     "  --join-timeout <s>                自动部署后等待子端入网的秒数（默认 60）\n"
                     "  --no-banner                       跳过启动字幕\n"
                     "  -h, --help                        显示帮助\n"
                     "  -v, --version                     显示版本\n"
                     "\n"
                     "示例：\n"
                     "  mahe                                         # 交互式控制台（干净启动）\n"
                     "  mahe --test --rounds 20                      # 自测：2 个本地 Worker + 自动训练\n"
                     "  mahe train --no-auto-deploy                  # 仅等待已有 Worker，不自动扫描部署\n"
                     "  mahe worker --master 192.168.1.10            # 子端入网\n"
                     "  mahe scan --subnet 192.168.1.0/24            # 扫描局域网\n"
                     "  mahe deploy --host 192.168.1.20              # SSH 一键推送二进制并启动 Worker\n");
}

// ---------------------------------------------------------------------------
// 交互式控制台
// ---------------------------------------------------------------------------

namespace {

class ConsoleApp {
 public:
  explicit ConsoleApp(const Opts& opts)
      : opts_(opts),
        settings_(base_settings(opts)),
        master_host_(master_host_for(opts)),
        tcp_port_(int_opt(opts, "tcp-port", TCP_PORT)),
        udp_port_(int_opt(opts, "udp-port", UDP_PORT)),
        tty_(stdout_is_tty()) {}

  void start() {
    set_log_sink([this](const std::string& line) { print(line); });
    if (!opts_.flag("no-banner")) play_banner();
    print("[UI] 控制台初始化完成，通知训练模块开始初始化");
    init_runtime();
    print("[INIT] 训练模块初始化完成");
    print("[INIT] 环境已就绪：主控地址 " + master_host_ +
          "，输入编号选择操作");

    if (opts_.flag("test")) {
      print("[INIT] 自测模式：自动拉起 2 个本地 Worker 并开始训练");
      Settings s = settings_;
      s.min_workers = std::max(2, s.min_workers);
      start_training(s);
      if (!stdin_is_tty()) {
        if (train_thread_.joinable()) train_thread_.join();
        shutdown();
        return;
      }
    }
    menu_loop();
  }

 private:
  void print(const std::string& line) {
    std::lock_guard<std::mutex> lk(g_out_mtx);
    if (prompt_active_ && tty_ && !prompt_text_.empty()) {
      std::cout << "\r\x1b[2K" << line << '\n' << prompt_text_;
    } else {
      std::cout << line << '\n';
    }
    std::cout.flush();
  }

  std::string ask(const std::string& question) {
    {
      std::lock_guard<std::mutex> lk(g_out_mtx);
      prompt_text_ = question;
      prompt_active_ = true;
      std::cout << question;
      std::cout.flush();
    }
    std::string line;
    if (!std::getline(std::cin, line)) line.clear();
    {
      std::lock_guard<std::mutex> lk(g_out_mtx);
      prompt_active_ = false;
      prompt_text_.clear();
    }
    return trim(line);
  }

  void play_banner() {
    const std::vector<std::string> lines = {
        "  __  __    _    _   _ _____ ",
        " |  \\/  |  /_\\  | | | | ____|",
        " | |\\/| | / _ \\ | |_| |  _|  ",
        " | |  | |/ ___ \\|  _  | |___ ",
        " |_|  |_/_/   \\_\\_| |_|_____|",
        "",
        "MAHE",
        "分布式 AI 训练框架",
        "把宿舍、办公室里的闲置电脑，变成一台能训练的 AI 集群",
        "────────────────────────────────────────────────────────"};
    for (const auto& line : lines) {
      print(line);
      if (tty_) sleep_ms(60);
    }
    print("[字幕] 控制台界面已就绪");
  }

  void on_master_event(const MasterEvent& ev) {
    if (ev.type == "round") {
      std::lock_guard<std::mutex> lk(rounds_mtx_);
      rounds_.push_back(ev);
    } else if (ev.type == "node_join") {
      print(fmt("[NODE] 节点入网：#%u %s（%u 核，score=%.2f）", ev.id,
                ev.name.c_str(), ev.cores, ev.score));
    } else if (ev.type == "node_dead") {
      print(fmt("[WARN] 节点离线：#%u %s", ev.id, ev.name.c_str()));
    } else if (ev.type == "node_removed") {
      print(fmt("[NODE] 节点 #%u 已移出分组", ev.id));
    } else if (ev.type == "train_start") {
      print(fmt("[TRAIN] 训练开始（%s，%d 轮）", ev.dataset.c_str(), ev.rounds));
    } else if (ev.type == "train_end") {
      print(fmt("[TRAIN] 训练结束（round=%d%s）", ev.round,
                ev.reason.empty() ? "" : (", " + ev.reason).c_str()));
    }
  }

  CatalogInfo refresh_datasets(bool quiet) {
    try {
      std::string base =
          opts_.has("community") ? opts_.get("community") : community_url();
      CatalogInfo info = catalog_info(base);
      datasets_ = info.datasets;
      community_ = info;
      if (!quiet) {
        print("[DATA] 数据集目录：" + std::to_string(info.datasets.size()) +
              " 个（社区 " + (info.configured ? info.url : "未配置") + "）");
        for (size_t i = 0; i < info.datasets.size(); ++i) {
          const auto& d = info.datasets[i];
          print(fmt("  [%zu] %s (%s) · %d 维 · %d 类 · %lld 样本 · %s", i + 1,
                    d.name.c_str(), d.id.c_str(), d.n_features, d.n_classes,
                    d.size, d.description.c_str()));
        }
      }
      return info;
    } catch (const std::exception& e) {
      if (!quiet) print(std::string("[WARN] 数据集目录刷新失败：") + e.what());
      CatalogInfo info;
      info.datasets = list_builtin();
      return info;
    }
  }

  void start_master_core() {
    print("[INIT] 初始化 C++ 核心（传输 / 发现 / 调度 / SIMD）…");
    MasterConfig mc;
    mc.cluster_name = opts_.get("cluster-name", "");
    if (mc.cluster_name.empty()) mc.cluster_name = "mahe-demo";
    mc.token = token_of(opts_);
    mc.tcp_port = static_cast<uint16_t>(tcp_port_);
    mc.udp_port = static_cast<uint16_t>(udp_port_);
    mc.enable_beacon = true;
    mc.heartbeat_timeout_ms = 10000;
    if (!core_.start_master(mc)) {
      throw std::runtime_error("训练核心启动失败：TCP " +
                               std::to_string(tcp_port_) + " 可能被占用");
    }
    core_started_ = true;
    print(fmt("[INIT] 传输层就绪：TCP %d / UDP %d", tcp_port_, udp_port_));
    print(fmt("[INIT] 计算内核：%s", kernel::active_impl()));
  }

  void spawn_demo_workers() {
    std::string self = self_exe_path();
    if (self.empty()) self = "mahe";
    for (int i = 0; i < 2; ++i) {
      auto proc = std::make_unique<ChildProcess>();
      std::vector<std::string> argv = {
          self,
          "worker",
          "--master",
          "127.0.0.1",
          "--master-port",
          std::to_string(tcp_port_),
          "--token",
          token_of(opts_),
          "--name",
          fmt("demo-w%d", i),
          "--hidden",
          std::to_string(settings_.hidden)};
      proc->start(argv, nullptr,
                  [this](const std::string& line) { print(line); });
      demo_workers_.push_back(std::move(proc));
    }
  }

  void init_runtime() {
    start_master_core();
    DatasetSpec spec = normalize_spec(settings_.dataset);
    master_ = std::make_unique<MasterNode>(
        core_, settings_.hidden, spec,
        [this](const MasterEvent& ev) { on_master_event(ev); });
    print("[INIT] 参数服务器、评估器与检查点模块就绪");
    print("[INIT] 默认数据集：" + spec.name);
    if (opts_.flag("test")) {
      spawn_demo_workers();
      print("[INIT] 自测模式：已启动 2 个本地 Worker");
    }
    status_ = "ready";
    refresh_datasets(true);
    print(std::string("[INIT] 智能助手：") +
          (agent_status().enabled ? "已启用" : "待启用（设置 DEEPSEEK_API_KEY）"));
  }

  bool start_training(const Settings& settings) {
    if (running_.load()) {
      print("[WARN] 训练已在进行中");
      return false;
    }
    if (!master_) {
      print("[ERROR] 训练模块尚未初始化");
      return false;
    }
    std::string err = validate_settings(settings);
    if (!err.empty()) {
      print("[ERROR] " + err);
      return false;
    }
    DatasetSpec spec = normalize_spec(settings.dataset);
    std::string dir = path_dirname(path_absolute(settings.model_path));
    if (!dir.empty() && !mkdirs(dir)) {
      print("[ERROR] 保存目录不可用：" + dir);
      return false;
    }
    settings_ = settings;
    Estimate est = estimate_training(spec, settings.rounds, settings.k_steps,
                                     settings.batch, settings.min_workers);
    print(fmt("[TRAIN] 开始训练：%s · %d 轮 × %d 步 · batch=%d · 等效 %.2f epoch（%s）",
              spec.name.c_str(), settings.rounds, settings.k_steps,
              settings.batch, est.epochs, est.verdict.c_str()));
    print("[TRAIN] 模型保存位置：" + settings.model_path);
    running_.store(true);
    status_ = "training";
    if (train_thread_.joinable()) train_thread_.join();
    train_thread_ = std::thread([this, settings, spec] {
      try {
        TrainOptions to;
        to.rounds = settings.rounds;
        to.k_steps = settings.k_steps;
        to.batch = settings.batch;
        to.lr = settings.lr;
        to.min_workers = settings.min_workers;
        to.ckpt_path = settings.model_path;
        to.has_dataset = true;
        to.dataset = spec;
        to.wait_timeout_s = float_opt(opts_, "wait-timeout", 300);
        master_->train(to);
        if (master_->stop_flag.load()) {
          print("[WARN] 训练已停止");
          status_ = "stopped";
        } else {
          print("[TRAIN] 训练结束，模型已保存：" + settings.model_path);
          status_ = "done";
        }
      } catch (const std::exception& e) {
        print(std::string("[ERROR] 训练异常：") + e.what());
        status_ = "error";
      }
      running_.store(false);
    });
    return true;
  }

  long long wait_for_alive(long long expected, int timeout_ms,
                           std::function<void(long long, long long)> on_tick) {
    uint64_t deadline = now_ms() + static_cast<uint64_t>(timeout_ms);
    long long alive = static_cast<long long>(core_.scheduler().alive_count());
    long long last = -1;
    for (;;) {
      if (on_tick && alive != last) {
        last = alive;
        on_tick(alive, expected);
      }
      if (alive >= expected || now_ms() >= deadline) return alive;
      sleep_ms(500);
      alive = static_cast<long long>(core_.scheduler().alive_count());
    }
  }

  // 开始训练前：自动检测合格设备 → 安装训练后端 → 等待入网；返回应等待的最少 Worker 数（-1 表示取消）。
  int auto_prepare_workers(const Settings& settings) {
    long long alive_before = 0;
    for (const auto& n : master_->nodes())
      if (n.alive) ++alive_before;
    int min_workers = settings.min_workers;
    if (!auto_deploy_enabled(opts_)) return min_workers;
    print("[AUTO] 自动检测符合要求的设备并安装训练后端…");
    AutoDeployOptions aopts;
    aopts.subnet = opts_.get("subnet", "");
    aopts.user = opts_.get("user", "");
    aopts.key = opts_.get("key", "");
    aopts.cfg = deploy_config_for(opts_);
    aopts.on_log = [this](const std::string& line) { print(line); };
    AutoDeploySummary res = auto_deploy_workers(aopts);
    if (res.deployed > 0) {
      long long expected = alive_before + res.deployed;
      double join_timeout = float_opt(opts_, "join-timeout", DEFAULT_JOIN_TIMEOUT);
      print(fmt("[AUTO] %d 台设备训练后端已启动，等待入网（最多 %.0fs）…",
                res.deployed, join_timeout));
      long long alive_now = wait_for_alive(
          expected, static_cast<int>(join_timeout * 1000),
          [this](long long alive, long long want) {
            print(fmt("[AUTO] Worker 入网进度：%lld/%lld", alive, want));
          });
      min_workers = static_cast<int>(std::max<long long>(min_workers, alive_now));
      print(fmt("[AUTO] 当前在线 Worker：%lld 台", alive_now));
    } else if (alive_before == 0) {
      print("[WARN] 未发现可自动部署的设备，也没有在线 Worker；可先用 [4] 扫描/手动部署，或加 --test 本机自测");
      std::string go = ask("仍然开始等待 Worker 入网？[y/N]: ");
      if (!is_yes(go)) return -1;
    }
    return min_workers;
  }

  void interactive_start_training() {
    if (running_.load()) {
      print("[WARN] 训练已在进行中");
      return;
    }
    CatalogInfo info = refresh_datasets(true);
    const auto& list = info.datasets;
    if (list.empty()) {
      print("[ERROR] 没有可用数据集");
      return;
    }
    print("可用数据集：");
    for (size_t i = 0; i < list.size(); ++i) {
      const auto& d = list[i];
      print(fmt("  [%zu] %s (%s) · %d 维 · %d 类 · %lld 样本", i + 1,
                d.name.c_str(), d.id.c_str(), d.n_features, d.n_classes,
                d.size));
      long long rr = 20, rk = 20, rb = 64;
      auto it = d.recommended.find("rounds");
      if (it != d.recommended.end()) rr = it->second;
      it = d.recommended.find("k_steps");
      if (it != d.recommended.end()) rk = it->second;
      it = d.recommended.find("batch");
      if (it != d.recommended.end()) rb = it->second;
      print(fmt("      %s · 推荐 rounds=%lld k_steps=%lld batch=%lld",
                d.description.c_str(), rr, rk, rb));
    }
    std::string pick =
        ask(fmt("选择数据集 [1-%zu]（默认 1）: ", list.size()));
    long long idx = 0;
    if (!pick.empty()) {
      char* end = nullptr;
      long long v = std::strtoll(pick.c_str(), &end, 10);
      if (!end || *end != '\0' || v < 1 ||
          v > static_cast<long long>(list.size())) {
        print("[WARN] 无效选择，已取消");
        return;
      }
      idx = v - 1;
    }
    const DatasetSpec& spec = list[static_cast<size_t>(idx)];
    long long def_rounds = 20, def_k = 20, def_batch = 64;
    auto it = spec.recommended.find("rounds");
    if (it != spec.recommended.end()) def_rounds = it->second;
    it = spec.recommended.find("k_steps");
    if (it != spec.recommended.end()) def_k = it->second;
    it = spec.recommended.find("batch");
    if (it != spec.recommended.end()) def_batch = it->second;

    std::string rounds_raw = ask(fmt("轮数 rounds [%lld]: ", def_rounds));
    std::string k_raw = ask(fmt("每轮步数 k_steps [%lld]: ", def_k));
    std::string batch_raw = ask(fmt("批大小 batch [%lld]: ", def_batch));
    std::string lr_raw = ask("学习率 lr [0.5]: ");
    std::string def_path = settings_.model_path;
    std::string path_raw = ask("模型保存位置 [" + def_path + "]: ");

    auto parse_ll = [](const std::string& raw, long long def) -> long long {
      if (raw.empty()) return def;
      char* end = nullptr;
      long long v = std::strtoll(raw.c_str(), &end, 10);
      return (end && *end == '\0') ? v : def;
    };
    auto parse_d = [](const std::string& raw, double def) -> double {
      if (raw.empty()) return def;
      char* end = nullptr;
      double v = std::strtod(raw.c_str(), &end);
      return (end && *end == '\0') ? v : def;
    };

    std::string model_path = path_raw.empty() ? def_path : path_raw;
    if (!path_has_extension(model_path)) model_path += ".npz";
    Settings settings = settings_;
    settings.dataset = spec.id;
    settings.dataset_name = spec.name;
    settings.rounds = static_cast<int>(parse_ll(rounds_raw, def_rounds));
    settings.k_steps = static_cast<int>(parse_ll(k_raw, def_k));
    settings.batch = static_cast<int>(parse_ll(batch_raw, def_batch));
    settings.lr = parse_d(lr_raw, 0.5);
    settings.model_path = model_path;
    std::string err = validate_settings(settings);
    if (!err.empty()) {
      print("[ERROR] " + err);
      return;
    }
    Estimate est = estimate_training(spec, settings.rounds, settings.k_steps,
                                     settings.batch, settings.min_workers);
    print(fmt("[估算] 总步数 %lld · 每轮样本 %lld · 等效 %.2f epoch（%s）",
              est.steps_total, est.samples_per_round, est.epochs,
              est.verdict.c_str()));
    std::string confirm = to_lower(ask("确认开始训练？[Y/n]: "));
    if (confirm == "n" || confirm == "no") {
      print("[UI] 已取消");
      return;
    }
    int min_workers = auto_prepare_workers(settings);
    if (min_workers < 0) {
      print("[UI] 已取消");
      return;
    }
    settings.min_workers = min_workers;
    start_training(settings);
  }

  void stop_training() {
    if (!running_.load() || !master_) {
      print("[UI] 当前没有进行中的训练");
      return;
    }
    master_->stop_flag.store(true);
    print("[WARN] 收到停止训练指令");
  }

  void show_status() {
    print("状态：" + status_ + (running_.load() ? "（训练中）" : ""));
    print(fmt("主控地址：%s · TCP %d / UDP %d", master_host_.c_str(), tcp_port_,
              udp_port_));
    print(fmt("计算内核：%s", kernel::active_impl()));
    auto nodes = master_ ? master_->nodes() : std::vector<NodeInfo>();
    if (nodes.empty()) {
      print("节点：暂无");
    } else {
      print(fmt("节点（%zu）：", nodes.size()));
      for (const auto& n : nodes) {
        print(fmt("  #%u %s · %u 核 · score=%.2f · %s", n.id, n.name.c_str(),
                  n.cores, n.score, n.alive ? "在线" : "离线"));
      }
    }
    std::vector<MasterEvent> last;
    {
      std::lock_guard<std::mutex> lk(rounds_mtx_);
      size_t start = rounds_.size() > 5 ? rounds_.size() - 5 : 0;
      for (size_t i = start; i < rounds_.size(); ++i) last.push_back(rounds_[i]);
    }
    if (!last.empty()) {
      print("最近轮次：");
      for (const auto& r : last) {
        print(fmt("  round=%d workers=%d loss=%.4f acc=%.4f", r.round,
                  r.workers, r.eval_loss, r.eval_acc));
      }
    }
  }

  int deploy_to_device(const Device& dev) {
    DeployConfig cfg = deploy_config_for(opts_);
    print(fmt("[DEPLOY] 开始部署 %s (%s)", dev.name.c_str(), dev.ip.c_str()));
    DeployOptions dopts;
    dopts.user = opts_.get("user", "");
    dopts.key_path = opts_.get("key", "");
    dopts.on_log = [this](const std::string& text) {
      print("[DEPLOY] " + text);
    };
    try {
      int rc = run_ssh_deploy(dev.ip, cfg, dopts);
      if (rc == 0)
        print("[DEPLOY] 部署完成，等待 Worker 入网");
      else
        print(fmt("[DEPLOY] 部署失败（退出码 %d），可改用手动部署", rc));
      return rc;
    } catch (const std::exception& e) {
      print(std::string("[ERROR] 部署失败：") + e.what());
      return -1;
    }
  }

  void interactive_scan_deploy() {
    print("[SCAN] 正在扫描局域网…");
    ScanOptions sopts;
    sopts.subnet = opts_.get("subnet", "");
    sopts.on_device = [this](const Device& dev) {
      print(fmt("[SCAN] 发现 %s（%s）· %s%s", dev.name.c_str(),
                dev.type.c_str(), dev.ip.c_str(),
                dev.candidate ? "" : "（非候选）"));
    };
    sopts.on_log = [this](const std::string& kind, const std::string& text) {
      print("[" + kind + "] " + text);
    };
    std::vector<Device> devices;
    try {
      devices = scan_devices(sopts);
    } catch (const std::exception& e) {
      print(std::string("[ERROR] 扫描失败：") + e.what());
      return;
    }
    devices_ = devices;
    bool show_all = opts_.flag("all");
    std::vector<Device> shown;
    for (const auto& d : devices)
      if (show_all || d.candidate) shown.push_back(d);
    if (shown.empty()) {
      print("[WARN] 没有候选设备；可用 mahe scan --all 查看全部在线主机");
      return;
    }
    print("");
    for (const auto& line : format_device_table(shown)) print(line);
    print("");
    std::string answer = ask(
        "输入序号部署（可多选，如 1,3）；a=自动部署全部合格设备；m=生成手动脚本；回车=返回: ");
    if (answer.empty()) return;
    std::string low = to_lower(answer);
    if (low == "m") {
      interactive_manual_script();
      return;
    }
    if (low == "a") {
      auto targets = select_deploy_targets(devices_);
      if (targets.empty()) {
        print("[WARN] 没有可自动部署的合格设备（需开放 SSH 且未运行 MAHE）");
        return;
      }
      std::string ok = ask(fmt("自动部署全部 %zu 台合格设备（安装训练后端并启动 Worker）？[y/N]: ",
                               targets.size()));
      if (!is_yes(ok)) {
        print("[UI] 已取消");
        return;
      }
      for (const auto& dev : targets) deploy_to_device(dev);
      return;
    }
    std::vector<size_t> idxs;
    for (const auto& tok : split_ws(replace_all(answer, ",", " "))) {
      char* end = nullptr;
      long v = std::strtol(tok.c_str(), &end, 10);
      if (end && *end == '\0' && v >= 1 &&
          v <= static_cast<long>(shown.size()))
        idxs.push_back(static_cast<size_t>(v - 1));
    }
    if (idxs.empty()) {
      print("[WARN] 无效序号");
      return;
    }
    std::sort(idxs.begin(), idxs.end());
    idxs.erase(std::unique(idxs.begin(), idxs.end()), idxs.end());
    for (size_t idx : idxs) {
      const Device& dev = shown[idx];
      if (dev.channel != "ssh") {
        print(fmt("[WARN] %s（%s）未开放 SSH，请使用手动部署脚本",
                  dev.name.c_str(), dev.ip.c_str()));
        continue;
      }
      std::string ok = ask(fmt("确认部署到 %s（%s）？[y/N]: ", dev.name.c_str(),
                               dev.ip.c_str()));
      if (!is_yes(ok)) {
        print("[UI] 已跳过");
        continue;
      }
      deploy_to_device(dev);
    }
  }

  void interactive_manual_script() {
    std::string plat = trim(ask(
        "目标平台 [1] POSIX / [2] Windows PowerShell（默认 1）: "));
    std::string name = plat == "2" ? "windows" : "posix";
    DeployConfig cfg = deploy_config_for(opts_);
    std::string script = script_for(cfg, name);
    std::string file = name == "windows" ? "mahe-deploy-worker.ps1"
                                         : "mahe-deploy-worker.sh";
    if (!write_file(file, script)) {
      print("[ERROR] 写入部署脚本失败：" + file);
      return;
    }
    if (name == "posix") set_executable(file);
    print("[OK] 手动部署脚本已生成：" + path_absolute(file));
    print(manual_hint(cfg));
  }

  void interactive_node_manage() {
    auto nodes = master_ ? master_->nodes() : std::vector<NodeInfo>();
    if (nodes.empty()) {
      print("暂无节点");
      return;
    }
    for (size_t i = 0; i < nodes.size(); ++i) {
      const auto& n = nodes[i];
      print(fmt("  [%zu] #%u %s · %u 核 · %s", i + 1, n.id, n.name.c_str(),
                n.cores, n.alive ? "在线" : "离线"));
    }
    std::string ans =
        ask("输入序号移出节点；a=清空全部；回车=返回: ");
    if (ans.empty()) return;
    if (to_lower(ans) == "a") {
      auto ids = master_->clear_nodes();
      print(fmt("[NODE] 已清空 %zu 个节点", ids.size()));
      return;
    }
    char* end = nullptr;
    long idx = std::strtol(ans.c_str(), &end, 10);
    if (!end || *end != '\0' || idx < 1 ||
        idx > static_cast<long>(nodes.size())) {
      print("[WARN] 无效序号");
      return;
    }
    const auto& node = nodes[static_cast<size_t>(idx - 1)];
    std::string ok = ask(fmt("确认移出节点 #%u %s？[y/N]: ", node.id,
                             node.name.c_str()));
    if (is_yes(ok)) {
      master_->kick(node.id);
      print(fmt("[NODE] 节点 %u 已移出分组", node.id));
    }
  }

  void interactive_agent() {
    AgentStatus st = agent_status();
    if (!st.enabled) {
      print("[WARN] " + st.hint);
      return;
    }
    std::string text = ask("你: ");
    if (text.empty()) return;
    try {
      std::string reply = agent_ask(text, agent_history_);
      agent_history_.push_back({"user", text});
      agent_history_.push_back({"assistant", reply});
      print("助手: " + reply);
    } catch (const std::exception& e) {
      print(std::string("[ERROR] ") + e.what());
    }
  }

  void show_menu() {
    print("");
    print("──────── MAHE 控制台 ────────");
    print("状态：" + status_ + (running_.load() ? "（训练中）" : "") +
          " · 主控 " + master_host_);
    print("[1] 开始训练（自动检测并部署合格设备）  [2] 停止训练  [3] 查看状态");
    print("[4] 扫描局域网并部署子端                [5] 生成手动部署脚本");
    print("[6] 节点管理        [7] 刷新数据集目录  [8] 智能助手");
    print("[9] 退出");
  }

  void handle_menu(const std::string& choice) {
    if (choice == "1")
      interactive_start_training();
    else if (choice == "2")
      stop_training();
    else if (choice == "3")
      show_status();
    else if (choice == "4")
      interactive_scan_deploy();
    else if (choice == "5")
      interactive_manual_script();
    else if (choice == "6")
      interactive_node_manage();
    else if (choice == "7")
      refresh_datasets(false);
    else if (choice == "8")
      interactive_agent();
    else
      print("[WARN] 未知选项：" + choice);
  }

  void menu_loop() {
    for (;;) {
      show_menu();
      std::string choice = ask("mahe> ");
      if (choice == "9" || choice == "q" || choice == "quit" ||
          choice == "exit")
        break;
      if (choice.empty()) continue;
      try {
        handle_menu(choice);
      } catch (const std::exception& e) {
        print(std::string("[ERROR] ") + e.what());
      }
    }
    shutdown();
  }

  void shutdown() {
    if (master_) master_->stop_flag.store(true);
    if (train_thread_.joinable()) train_thread_.join();
    for (auto& w : demo_workers_) {
      if (w) {
        w->kill();
        w->wait_for(2000);
      }
    }
    demo_workers_.clear();
    core_.stop();
    core_started_ = false;
    set_log_sink(nullptr);
  }

  Opts opts_;
  Settings settings_;
  CoreNode core_;
  bool core_started_ = false;
  std::unique_ptr<MasterNode> master_;
  std::vector<std::unique_ptr<ChildProcess>> demo_workers_;
  std::atomic<bool> running_{false};
  std::thread train_thread_;
  std::string status_ = "booting";
  std::mutex rounds_mtx_;
  std::vector<MasterEvent> rounds_;
  std::vector<DatasetSpec> datasets_;
  CatalogInfo community_;
  std::vector<Device> devices_;
  std::vector<ChatMessage> agent_history_;
  std::string master_host_;
  int tcp_port_;
  int udp_port_;
  bool tty_;
  std::string prompt_text_;
  bool prompt_active_ = false;
};

// ---------------------------------------------------------------------------
// 非交互子命令
// ---------------------------------------------------------------------------

void start_master_core_standalone(CoreNode& core, const Opts& opts,
                                  const std::function<void(const std::string&, const std::string&)>& info) {
  info("INIT", "初始化 C++ 核心（传输 / 发现 / 调度 / SIMD）…");
  MasterConfig mc;
  mc.cluster_name = opts.get("cluster-name", "");
  if (mc.cluster_name.empty()) mc.cluster_name = "mahe-demo";
  mc.token = token_of(opts);
  int tcp_port = int_opt(opts, "tcp-port", TCP_PORT);
  int udp_port = int_opt(opts, "udp-port", UDP_PORT);
  mc.tcp_port = static_cast<uint16_t>(tcp_port);
  mc.udp_port = static_cast<uint16_t>(udp_port);
  mc.enable_beacon = true;
  mc.heartbeat_timeout_ms = 10000;
  if (!core.start_master(mc))
    throw std::runtime_error("训练核心启动失败：TCP " + std::to_string(tcp_port) +
                             " 可能被占用");
  info("INIT", fmt("传输层就绪：TCP %d / UDP %d", tcp_port, udp_port));
  info("INIT", fmt("计算内核：%s", kernel::active_impl()));
}

std::atomic<bool> g_sigint{false};
void on_sigint(int) { g_sigint.store(true); }

int run_headless_master(const Opts& opts) {
  Settings settings = base_settings(opts);
  std::string err = validate_settings(settings);
  if (!err.empty()) throw std::runtime_error(err);
  DatasetSpec spec = normalize_spec(settings.dataset);
  auto info = [](const std::string& kind, const std::string& text) {
    log_emit(kind, "mahe.demo", text);
  };

  CoreNode core;
  start_master_core_standalone(core, opts, info);
  MasterNode master(core, settings.hidden, spec,
                    [](const MasterEvent& ev) {
                      if (ev.type == "round") return;
                      if (ev.type == "node_join") {
                        log_emit("NODE", "mahe.demo",
                                 fmt("节点入网：#%u %s（%u 核，score=%.2f）",
                                     ev.id, ev.name.c_str(), ev.cores,
                                     ev.score));
                      } else if (ev.type == "node_dead") {
                        log_emit("WARN", "mahe.demo",
                                 fmt("节点离线：#%u %s", ev.id, ev.name.c_str()));
                      } else if (ev.type == "node_removed") {
                        log_emit("NODE", "mahe.demo",
                                 fmt("节点 #%u 已移出分组", ev.id));
                      } else if (ev.type == "train_start") {
                        log_emit("TRAIN", "mahe.demo",
                                 fmt("训练开始（%s，%d 轮）", ev.dataset.c_str(),
                                     ev.rounds));
                      } else if (ev.type == "train_end") {
                        log_emit("TRAIN", "mahe.demo",
                                 fmt("训练结束（round=%d%s）", ev.round,
                                     ev.reason.empty()
                                         ? ""
                                         : (", " + ev.reason).c_str()));
                      }
                    });

  std::vector<std::unique_ptr<ChildProcess>> workers;
  if (opts.flag("test")) {
    std::string self = self_exe_path();
    if (self.empty()) self = "mahe";
    int tcp_port = int_opt(opts, "tcp-port", TCP_PORT);
    for (int i = 0; i < 2; ++i) {
      auto proc = std::make_unique<ChildProcess>();
      std::vector<std::string> argv = {
          self,
          "worker",
          "--master",
          "127.0.0.1",
          "--master-port",
          std::to_string(tcp_port),
          "--token",
          token_of(opts),
          "--name",
          fmt("demo-w%d", i),
          "--hidden",
          std::to_string(settings.hidden)};
      proc->start(argv, nullptr,
                  [](const std::string& line) {
                    std::lock_guard<std::mutex> lk(g_out_mtx);
                    std::cerr << line << '\n';
                  });
      workers.push_back(std::move(proc));
    }
    info("INIT", "自测模式：已启动 2 个本地 Worker");
  }

  g_sigint.store(false);
  std::signal(SIGINT, on_sigint);
  std::atomic<bool> watcher_run{true};
  std::thread watcher([&] {
    while (watcher_run.load()) {
      if (g_sigint.load()) master.stop_flag.store(true);
      sleep_ms(100);
    }
  });

  try {
    std::string dir = path_dirname(path_absolute(settings.model_path));
    if (!dir.empty()) mkdirs(dir);
    int min_workers = opts.flag("test")
                          ? std::max(2, settings.min_workers)
                          : settings.min_workers;
    if (!opts.flag("test") && auto_deploy_enabled(opts)) {
      long long alive_before =
          static_cast<long long>(core.scheduler().alive_count());
      info("AUTO", "自动检测符合要求的设备并安装训练后端…");
      AutoDeployOptions aopts;
      aopts.subnet = opts.get("subnet", "");
      aopts.user = opts.get("user", "");
      aopts.key = opts.get("key", "");
      aopts.cfg = deploy_config_for(opts);
      aopts.on_log = [&](const std::string& line) { info("AUTO", line); };
      AutoDeploySummary res = auto_deploy_workers(aopts);
      if (res.deployed > 0) {
        double join_timeout =
            float_opt(opts, "join-timeout", DEFAULT_JOIN_TIMEOUT);
        info("AUTO", fmt("%d 台设备训练后端已启动，等待入网（最多 %.0fs）…",
                         res.deployed, join_timeout));
        uint64_t deadline =
            now_ms() + static_cast<uint64_t>(join_timeout * 1000);
        long long last = -1;
        long long alive_now = 0;
        for (;;) {
          alive_now = static_cast<long long>(core.scheduler().alive_count());
          if (alive_now != last) {
            last = alive_now;
            info("AUTO", fmt("Worker 入网进度：%lld/%lld", alive_now,
                             alive_before + res.deployed));
          }
          if (alive_now >= alive_before + res.deployed || now_ms() >= deadline)
            break;
          sleep_ms(500);
        }
        min_workers =
            static_cast<int>(std::max<long long>(min_workers, alive_now));
      } else if (alive_before == 0) {
        info("WARN", "未发现可自动部署的设备，也没有在线 Worker");
      }
    }

    Estimate est = estimate_training(spec, settings.rounds, settings.k_steps,
                                     settings.batch, min_workers);
    info("TRAIN", fmt("开始训练：%s · %d 轮 × %d 步 · batch=%d · 等效 %.2f epoch（%s）",
                      spec.name.c_str(), settings.rounds, settings.k_steps,
                      settings.batch, est.epochs, est.verdict.c_str()));
    info("TRAIN", "模型保存位置：" + settings.model_path);
    TrainOptions to;
    to.rounds = settings.rounds;
    to.k_steps = settings.k_steps;
    to.batch = settings.batch;
    to.lr = settings.lr;
    to.min_workers = min_workers;
    to.ckpt_path = settings.model_path;
    to.has_dataset = true;
    to.dataset = spec;
    to.wait_timeout_s = float_opt(opts, "wait-timeout", 300);
    master.train(to);
  } catch (...) {
    watcher_run.store(false);
    watcher.join();
    for (auto& w : workers) {
      w->kill();
      w->wait_for(2000);
    }
    core.stop();
    throw;
  }
  watcher_run.store(false);
  watcher.join();
  for (auto& w : workers) {
    w->kill();
    w->wait_for(2000);
  }
  core.stop();
  return 0;
}

int run_worker(const Opts& opts) {
  Logger log("mahe.worker");
  double score = micro_benchmark();
  log.info(fmt("算力基准分：%.2f", score));

  CoreNode core;
  int hidden = int_opt(opts, "hidden", 32);
  WorkerNode worker(core, hidden, 0);

  WorkerConfig wcfg;
  wcfg.node_name = opts.get("name", "");
  if (wcfg.node_name.empty()) wcfg.node_name = fmt("worker-%d", current_pid());
  wcfg.token = token_of(opts);
  wcfg.master_host = opts.get("master", "");
  wcfg.master_port = static_cast<uint16_t>(int_opt(opts, "master-port", TCP_PORT));
  wcfg.udp_port = static_cast<uint16_t>(int_opt(opts, "udp-port", UDP_PORT));
  wcfg.score = score;
  wcfg.heartbeat_ms = 3000;
  wcfg.discovery_timeout_ms = 10000;
  if (!core.start_worker(wcfg)) {
    core.stop();
    throw std::runtime_error("worker 入网失败（未发现 master 或 token 不匹配）");
  }
  log.info("已入网，等待 node_id 分配…");
  uint32_t id = 0;
  for (int i = 0; i < 100; ++i) {
    id = core.self_id();
    if (id != 0) break;
    sleep_ms(50);
  }
  log.info(fmt("node_id=%u，等待任务…", id));

  while (!worker.stop_flag.load() && core.is_running()) sleep_ms(200);
  core.stop();
  log.info("worker 已退出");
  return 0;
}

void print_device_json(const std::vector<Device>& devices, bool pretty) {
  Json arr = Json::array();
  for (const auto& d : devices) arr.push(d.to_json());
  out_line(arr.dump(pretty ? 2 : -1));
}

int run_scan_command(const Opts& opts) {
  ScanOptions sopts;
  sopts.subnet = opts.get("subnet", "");
  sopts.on_log = [](const std::string& kind, const std::string& text) {
    std::lock_guard<std::mutex> lk(g_out_mtx);
    std::cerr << "[" << kind << "] " << text << '\n';
    std::cerr.flush();
  };
  auto devices = scan_devices(sopts);
  if (opts.flag("json")) {
    print_device_json(devices, true);
    return 0;
  }
  bool show_all = opts.flag("all");
  std::vector<Device> shown;
  for (const auto& d : devices)
    if (show_all || d.candidate) shown.push_back(d);
  if (shown.empty()) {
    out_line("[WARN] 没有候选设备；可用 mahe scan --all 查看全部在线主机");
    return 0;
  }
  for (const auto& line : format_device_table(shown)) out_line(line);
  if (!stdin_is_tty() || opts.flag("no-prompt")) return 0;

  auto ask = [](const std::string& q) {
    out_raw(q);
    std::string line;
    if (!std::getline(std::cin, line)) line.clear();
    return trim(line);
  };
  std::string answer =
      ask("输入序号部署（可多选，如 1,3）；m=生成手动脚本；回车=退出: ");
  if (answer.empty()) return 0;
  if (to_lower(answer) == "m") {
    std::string platform =
        to_lower(ask("目标平台 [posix/windows]（默认 posix）: "));
    std::string name = platform == "windows" ? "windows" : "posix";
    out_raw(script_for(deploy_config_for(opts), name));
    return 0;
  }
  std::vector<size_t> idxs;
  for (const auto& tok : split_ws(replace_all(answer, ",", " "))) {
    char* end = nullptr;
    long v = std::strtol(tok.c_str(), &end, 10);
    if (end && *end == '\0' && v >= 1 &&
        v <= static_cast<long>(shown.size()))
      idxs.push_back(static_cast<size_t>(v - 1));
  }
  if (idxs.empty()) {
    out_line("[WARN] 无效序号");
    return 0;
  }
  std::sort(idxs.begin(), idxs.end());
  idxs.erase(std::unique(idxs.begin(), idxs.end()), idxs.end());
  for (size_t idx : idxs) {
    const Device& dev = shown[idx];
    if (dev.channel != "ssh") {
      out_line(fmt("[WARN] %s（%s）未开放 SSH，请使用手动部署脚本",
                   dev.name.c_str(), dev.ip.c_str()));
      continue;
    }
    std::string ok = ask(fmt("确认部署到 %s（%s）？[y/N]: ", dev.name.c_str(),
                             dev.ip.c_str()));
    if (!is_yes(ok)) {
      out_line("[UI] 已跳过");
      continue;
    }
    DeployOptions dopts;
    dopts.user = opts.get("user", "");
    dopts.key_path = opts.get("key", "");
    dopts.on_log = [](const std::string& line) { out_line(line); };
    run_ssh_deploy(dev.ip, deploy_config_for(opts), dopts);
  }
  return 0;
}

int run_deploy_command(const Opts& opts) {
  DeployConfig cfg = deploy_config_for(opts);
  if (opts.has("script")) {
    std::string platform = opts.flag("script") ? "posix" : opts.get("script");
    std::string script = script_for(cfg, platform);
    if (opts.has("output")) {
      std::string out = opts.get("output");
      if (!write_file(out, script))
        throw std::runtime_error("写入脚本失败：" + out);
      std::cerr << "[OK] 部署脚本已写入：" << path_absolute(out) << '\n';
    } else {
      out_raw(script);
    }
    return 0;
  }
  if (!opts.has("host"))
    throw std::runtime_error(
        "用法：mahe deploy --host <IP> [--user u] [--key 路径]  或  mahe deploy --script posix|windows [--output 文件]");
  std::string host = opts.get("host");
  std::cerr << "[DEPLOY] 目标：" << host << '\n';
  DeployOptions dopts;
  dopts.user = opts.get("user", "");
  dopts.key_path = opts.get("key", "");
  dopts.on_log = [](const std::string& line) {
    std::lock_guard<std::mutex> lk(g_out_mtx);
    std::cerr << line << '\n';
    std::cerr.flush();
  };
  int rc = run_ssh_deploy(host, cfg, dopts);
  return rc == 0 ? 0 : 1;
}

int run_datasets_command(const Opts& opts) {
  std::string base =
      opts.has("community") ? opts.get("community") : community_url();
  CatalogInfo info = catalog_info(base);
  if (opts.flag("json")) {
    Json j = Json::object();
    Json arr = Json::array();
    for (const auto& d : info.datasets) arr.push(spec_to_json(d));
    j.set("datasets", arr);
    Json comm = Json::object();
    comm.set("configured", Json::boolean(info.configured));
    comm.set("url", Json::string(info.url));
    comm.set("count", Json::integer(info.count));
    j.set("community", comm);
    out_line(j.dump(2));
    return 0;
  }
  out_line("数据集目录（" + std::to_string(info.datasets.size()) + " 个；社区：" +
           (info.configured ? info.url : "未配置") + "）");
  for (size_t i = 0; i < info.datasets.size(); ++i) {
    const auto& d = info.datasets[i];
    out_line(fmt("  [%zu] %s (%s)", i + 1, d.name.c_str(), d.id.c_str()));
    out_line(fmt("      %d 维 · %d 类 · %lld 样本 · 生成器 %s", d.n_features,
                 d.n_classes, d.size, d.generator.c_str()));
    out_line("      " + d.description);
    long long rr = 20, rk = 20, rb = 64;
    auto it = d.recommended.find("rounds");
    if (it != d.recommended.end()) rr = it->second;
    it = d.recommended.find("k_steps");
    if (it != d.recommended.end()) rk = it->second;
    it = d.recommended.find("batch");
    if (it != d.recommended.end()) rb = it->second;
    out_line(fmt("      推荐：rounds=%lld k_steps=%lld batch=%lld", rr, rk, rb));
  }
  return 0;
}

int run_ask_command(const Opts& opts) {
  std::string text = opts.has("text") ? opts.get("text") : join(opts.pos, " ");
  text = trim(text);
  if (text.empty()) throw std::runtime_error("用法：mahe ask \"你的问题\"");
  try {
    std::string reply = agent_ask(text, {});
    out_line(reply);
  } catch (const AgentUnavailable& e) {
    throw std::runtime_error(e.what());
  }
  return 0;
}

}  // namespace

int run_cli(const std::vector<std::string>& argv) {
  Opts opts = parse_args(argv);
  if (opts.flag("version")) {
    out_line(std::string("mahe ") + MAHE_VERSION);
    return 0;
  }
  if (opts.flag("help")) {
    out_raw(help_text());
    return 0;
  }

  static const std::set<std::string> known = {
      "console", "master", "train", "worker", "scan",
      "deploy", "datasets", "ask", "version", "demo", "help"};
  std::string role = to_lower(opts.get("role", ""));
  std::string cmd;
  bool consumed_pos = false;
  if (!opts.pos.empty()) {
    std::string first = opts.pos[0];
    if (known.count(first)) {
      cmd = first;
      opts.pos.erase(opts.pos.begin());
      consumed_pos = true;
    } else if (role.empty()) {
      throw std::runtime_error("未知命令：" + first + "。运行 mahe help 查看用法。");
    }
  }
  (void)consumed_pos;

  if (cmd.empty()) {
    if (role == "worker")
      cmd = "worker";
    else if (role == "demo") {
      cmd = "console";
      opts.flags.insert("test");
    } else if (role == "master") {
      cmd = "console";
    } else {
      std::string env_role = to_lower(env_or("MAHE_ENGINE_ROLE", ""));
      if (env_role == "worker")
        cmd = "worker";
      else if (env_role == "demo") {
        cmd = "console";
        opts.flags.insert("test");
      } else {
        cmd = "console";
      }
    }
  }
  if (cmd == "demo") {
    cmd = "console";
    opts.flags.insert("test");
  }
  if (cmd == "help") {
    out_raw(help_text());
    return 0;
  }
  if (cmd == "version") {
    out_line(std::string("mahe ") + MAHE_VERSION);
    return 0;
  }

  if (cmd == "console" || cmd == "master") {
    ConsoleApp app(opts);
    app.start();
    return 0;
  }
  if (cmd == "train") return run_headless_master(opts);
  if (cmd == "worker") return run_worker(opts);
  if (cmd == "scan") return run_scan_command(opts);
  if (cmd == "deploy") return run_deploy_command(opts);
  if (cmd == "datasets") return run_datasets_command(opts);
  if (cmd == "ask") return run_ask_command(opts);
  throw std::runtime_error("未知命令：" + cmd);
}

}  // namespace mahe
