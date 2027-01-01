// MAHE C++ 应用层单元测试：JSON / 随机数 / 数据 / 模型 / 协议 / 检查点 /
// 局域网归类 / 部署脚本 / 自动部署筛选 / CLI / 社区目录 / 端到端分布式训练。
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "agent.hpp"
#include "auto_deploy.hpp"
#include "cli.hpp"
#include "community.hpp"
#include "data.hpp"
#include "deployer.hpp"
#include "json.hpp"
#include "lan_scan.hpp"
#include "master.hpp"
#include "mahe/kernel.hpp"
#include "mahe/node.hpp"
#include "model.hpp"
#include "npz.hpp"
#include "rng.hpp"
#include "util.hpp"
#include "wire.hpp"
#include "worker.hpp"

using namespace mahe;

static int g_fail = 0;

#define CHECK(cond, name)                                                    \
  do {                                                                       \
    std::string _n = (name);                                                 \
    if (cond) {                                                              \
      std::printf("[PASS] %s\n", _n.c_str());                                \
    } else {                                                                 \
      std::printf("[FAIL] %s (line %d)\n", _n.c_str(), __LINE__);            \
      ++g_fail;                                                              \
    }                                                                        \
  } while (0)

#define CHECK_THROWS(expr, name)                                             \
  do {                                                                       \
    bool threw = false;                                                      \
    try {                                                                    \
      expr;                                                                  \
    } catch (const std::exception&) {                                        \
      threw = true;                                                          \
    }                                                                        \
    CHECK(threw, name);                                                      \
  } while (0)

static bool contains(const std::string& s, const std::string& sub) {
  return s.find(sub) != std::string::npos;
}

static void test_json() {
  Json j;
  std::string err;
  CHECK(Json::parse("{\"a\":1,\"b\":[true,null,\"x\\n\"],\"c\":{\"k\":0.5}}", j,
                    &err),
        "JSON 解析嵌套对象");
  CHECK(j.get("a").as_int() == 1, "JSON 数字");
  CHECK(j.get("b").is_array() && j.get("b").arr.size() == 3, "JSON 数组");
  CHECK(j.get("b").arr[0].as_bool() == true, "JSON 布尔");
  CHECK(j.get("b").arr[1].is_null(), "JSON null");
  CHECK(j.get("b").arr[2].as_string() == "x\n", "JSON 转义");
  CHECK(j.get("c").get("k").as_double() == 0.5, "JSON 嵌套取值");
  Json round;
  CHECK(Json::parse(j.dump(), round, &err), "JSON 序列化回读");
  CHECK(round.get("c").get("k").as_double() == 0.5, "JSON 回读一致");
  Json bad;
  CHECK(!Json::parse("{bad", bad, &err), "JSON 非法输入报错");
  Json uni;
  CHECK(Json::parse("\"\\u4f60\\u597d\"", uni, &err) && uni.str == "你好",
        "JSON unicode 转义");
}

static void test_rng() {
  Rng a(42), b(42);
  bool same = true;
  for (int i = 0; i < 100; ++i)
    if (a.next() != b.next()) same = false;
  CHECK(same, "RNG 确定性");
  Rng r(7);
  double n = r.normal();
  CHECK(std::isfinite(n), "RNG 正态分布有限值");
  auto perm = r.permutation(50);
  std::vector<int> seen(50, 0);
  bool ok = perm.size() == 50;
  for (int v : perm) {
    if (v < 0 || v >= 50 || seen[static_cast<size_t>(v)]) ok = false;
    seen[static_cast<size_t>(v)] = 1;
  }
  CHECK(ok, "RNG 排列是 0..n-1 的置换");
}

static void test_data() {
  for (const char* id : {"builtin:spiral3", "builtin:gauss3", "builtin:rings4"}) {
    DatasetSpec spec = normalize_spec(id);
    Dataset a = make_dataset(spec, 600);
    Dataset b = make_dataset(spec, 600);
    bool same = a.X.size() == static_cast<size_t>(600 * spec.n_features) &&
                a.y.size() == 600 && a.X == b.X && a.y == b.y;
    CHECK(same, std::string("数据集确定性重建：") + id);
    std::vector<int> classes(spec.n_classes, 0);
    for (int y : a.y)
      if (y >= 0 && y < spec.n_classes) classes[static_cast<size_t>(y)] = 1;
    int distinct = 0;
    for (int c : classes) distinct += c;
    CHECK(distinct == spec.n_classes, std::string("类别数量：") + id);
  }
  CHECK_THROWS(normalize_spec("builtin:does-not-exist"), "拒绝未知数据集 id");
  Json evil = Json::object();
  evil.set("generator", Json::string("evil"));
  evil.set("n_features", Json::integer(2));
  evil.set("n_classes", Json::integer(2));
  evil.set("size", Json::integer(10));
  CHECK_THROWS(normalize_spec(evil), "拒绝未知生成器");
  Json custom = Json::object();
  custom.set("id", Json::string("community:custom"));
  custom.set("generator", Json::string("gauss3"));
  custom.set("n_features", Json::integer(2));
  custom.set("n_classes", Json::integer(3));
  custom.set("size", Json::integer(120));
  custom.set("seed", Json::integer(7));
  DatasetSpec cs = normalize_spec(custom);
  CHECK(cs.generator == "gauss3" && cs.size == 120, "normalize 合并自定义描述符");

  DatasetSpec spiral = normalize_spec("builtin:spiral3");
  Estimate est = estimate_training(spiral, 20, 20, 64, 2);
  CHECK(est.steps_total == 400 && est.steps_per_worker == 20 &&
            est.samples_per_round == 2560,
        "estimate 训练量口径");
  CHECK(std::fabs(est.epochs - 8.53) < 1e-9, "estimate epochs=8.53");
  CHECK(est.verdict == "训练量适中", "estimate verdict 适中");
  Estimate small = estimate_training(spiral, 1, 1, 1, 1);
  CHECK(contains(small.verdict, "偏少"), "estimate 偏少判定");

  DatasetSpec g = normalize_spec("builtin:gauss3");
  Dataset ds = make_dataset(g, 60);
  Dataset sh = shard_dataset(ds, 10, 20);
  CHECK(sh.y.size() == 20 && sh.X.size() == 20 * static_cast<size_t>(g.n_features),
        "shard 尺寸");
  CHECK(sh.y[0] == ds.y[10] && sh.X[0] == ds.X[10 * g.n_features],
        "shard 切片内容");
}

static void test_model() {
  MLP m(2, 8, 3, 0);
  CHECK(m.vector_size() == 2 * 8 + 8 + 8 * 3 + 3, "MLP 参数向量大小");
  auto vec = m.params();
  MLP m2(2, 8, 3, 1);
  m2.load(vec);
  CHECK(m2.params() == vec, "MLP 参数加载还原");
  CHECK_THROWS(m2.load(std::vector<float>(3, 0.0f)), "MLP 维度不符抛异常");

  DatasetSpec spec = normalize_spec("builtin:gauss3");
  Dataset ds = make_dataset(spec, 3000);
  MLP model(spec.n_features, 16, spec.n_classes, 0);
  const int d = spec.n_features;
  const int train_n = 1500;
  double first_loss = 0.0;
  for (int step = 0; step < 60; ++step) {
    auto res = model.loss_and_grads(ds.X.data(), ds.y.data(), train_n);
    if (step == 0) first_loss = res.loss;
    kernel::sgd_update_f32(model.params_mut().data(), res.grads.data(), 0.5f,
                           res.grads.size());
  }
  double acc = model.accuracy(ds.X.data() + train_n * d, ds.y.data() + train_n,
                              3000 - train_n);
  CHECK(first_loss > 0.5, "MLP 初始 loss > 0.5");
  CHECK(acc > 0.9, "MLP 在 gauss3 上收敛 (acc > 0.9)");
}

static void test_wire() {
  Json meta = Json::object();
  meta.set("task_id", Json::integer(7));
  meta.set("round", Json::integer(2));
  std::vector<float> v = {0.5f, -1.25f, 2.0f};
  std::string payload = wire_pack(meta, vec_to_blob(v));
  WireUnpacked up = wire_unpack(payload);
  CHECK(up.meta.get("task_id").as_int() == 7 &&
            up.meta.get("round").as_int() == 2,
        "wire 元数据往返");
  CHECK(blob_to_vec(up.blob) == v, "wire blob 往返");
  CHECK_THROWS(wire_unpack("abc"), "wire 截断负载抛异常");
}

static void test_npz() {
  CHECK(crc32("123456789") == 0xcbf43926u, "crc32 已知向量");
  std::vector<float> params = {0.5f, -1.25f, 2.0f};
  std::string buf = encode_checkpoint(params, 7);
  CHECK(buf.size() > 4 && buf.compare(0, 4, "PK\x03\x04") == 0,
        "检查点是 ZIP 容器");
  CHECK(contains(buf, "params.npy") && contains(buf, "round.npy"),
        "ZIP 包含 params.npy 与 round.npy");
  CHECK(contains(buf, "'descr': '<f4'") && contains(buf, "'shape': (3,)"),
        "params.npy 头描述正确");
  CHECK(contains(buf, "'descr': '<i8'"), "round.npy 头描述正确");
  size_t name_idx = buf.find("params.npy");
  size_t local_start = buf.rfind(std::string("PK\x03\x04", 4), name_idx);
  size_t npy_start = local_start + 30 + 10;
  CHECK(buf.compare(npy_start, 6, "\x93NUMPY") == 0, "NPY 魔数正确");
  uint16_t header_len = read_u16le(buf.data() + npy_start + 8);
  size_t data_start = npy_start + 10 + header_len;
  float v0 = 0.0f, v1 = 0.0f;
  std::memcpy(&v0, buf.data() + data_start, 4);
  std::memcpy(&v1, buf.data() + data_start + 4, 4);
  CHECK(v0 == 0.5f && v1 == -1.25f, "NPY 数据区数值正确");

  std::string path = "mahe_test_ckpt.npz";
  CHECK(save_checkpoint(path, params, 7), "save_checkpoint 写文件");
  std::string on_disk;
  CHECK(read_file(path, on_disk) && on_disk == buf, "检查点文件内容一致");
  std::error_code ec;
  std::filesystem::remove(path, ec);
}

static void test_lan_scan() {
  CHECK(normalize_mac("00-1A-2B-3C-4D-5E") == "00:1a:2b:3c:4d:5e",
        "normalizeMac 连字符");
  CHECK(normalize_mac("0:1a:2b:3c:4d:5e") == "00:1a:2b:3c:4d:5e",
        "normalizeMac 单位十六进制");
  CHECK(normalize_mac("at 00:11:22:33:44:55 on en0") == "00:11:22:33:44:55",
        "normalizeMac 行内提取");
  CHECK(normalize_mac("") == "" && normalize_mac("zz:zz:zz") == "" &&
            normalize_mac("00:00:00:00:00:00") == "" &&
            normalize_mac("ff:ff:ff:ff:ff:ff") == "" &&
            normalize_mac("01:00:5e:00:00:01") == "",
        "normalizeMac 拒绝无效/全零/广播/组播");

  CHECK(mac_vendor("00:14:22:aa:bb:cc") == "Dell", "macVendor Dell");
  CHECK(mac_vendor("8c:85:90:aa:bb:cc") == "Apple", "macVendor Apple");
  CHECK(mac_vendor("b8:27:eb:00:00:01") == "Raspberry Pi",
        "macVendor Raspberry Pi");
  CHECK(mac_vendor("de:ad:be:ef:00:01") == "", "macVendor 未知返回空");
  CHECK(mac_vendor("") == "", "macVendor 空串");

  CHECK(classify_os({445}) == std::make_pair(std::string("windows"),
                                              std::string("Windows 主机")),
        "classify 445 → windows");
  CHECK(classify_os({3389}).first == "windows", "classify 3389 → windows");
  CHECK(classify_os({22}).first == "linux", "classify 22 → linux");
  CHECK(classify_os({548}).first == "macos", "classify 548 → macos");
  CHECK(classify_os({}).first == "unknown", "classify 空 → unknown");

  CHECK(kind_of("", "", "", {9100}).first == "printer", "kindOf 打印端口");
  CHECK(kind_of("TP-Link", "", "", {}).first == "router", "kindOf 路由厂商");
  CHECK(kind_of("", "HOME-ROUTER", "", {}).first == "router", "kindOf 路由名称");
  CHECK(kind_of("Apple", "", "", {}).first == "apple", "kindOf Apple 无管理端口");
  CHECK(kind_of("Samsung", "", "", {}).first == "phone", "kindOf 手机厂商");
  CHECK(kind_of("Synology", "", "", {445}).first == "nas", "kindOf NAS");
  CHECK(kind_of("Dell", "", "", {}).first == "computer", "kindOf 电脑");
  CHECK(kind_of("", "", "", {}).first == "unknown", "kindOf 未知");
  auto k = kind_of("Apple", "mac-studio", "", {22});
  CHECK(k.first == "computer" && k.second == "Linux / Unix 主机",
        "kindOf 开放 SSH 的 Apple 识别为电脑");

  auto dc = deploy_channel("computer", {22});
  CHECK(dc.channel == "ssh" && dc.deployable, "deployChannel ssh");
  CHECK(deploy_channel("computer", {5985}).channel == "winrm", "deployChannel winrm");
  CHECK(deploy_channel("computer", {445}).channel == "manual", "deployChannel manual");
  CHECK(deploy_channel("router", {22}).channel == "none", "deployChannel 路由器 none");

  DescribeOptions o;
  o.latency_ms = 3.2;
  o.hostname = "DESKTOP-ABC";
  o.mac = "00:14:22:aa:bb:cc";
  o.ports = {22, 445};
  Device dev = describe_device("192.168.1.20", o);
  CHECK(dev.name == "DESKTOP-ABC" && dev.vendor == "Dell" &&
            dev.os == "windows" && dev.kind == "computer" &&
            dev.channel == "ssh" && dev.deployable && dev.candidate &&
            contains(dev.note, "SSH"),
        "describe 识别可自动部署候选设备");

  DescribeOptions w;
  w.hostname = "OFFICE-PC";
  w.mac = "b8:2a:72:11:22:33";
  w.ports = {3389, 5985};
  Device wd = describe_device("192.168.1.21", w);
  CHECK(wd.channel == "winrm" && !wd.deployable && wd.candidate,
        "describe WinRM 设备为候选但需手动");

  DescribeOptions m;
  m.hostname = "RACK-NODE";
  m.mac = "1c:87:2c:00:00:01";
  m.ports = {MAHE_PORT};
  Device md = describe_device("192.168.1.30", m);
  CHECK(md.mahe && md.candidate && contains(md.note, "MAHE"),
        "describe 识别已运行 MAHE 的设备");

  DescribeOptions p;
  p.netbios = "HP-LaserJet";
  p.mac = "00:1e:8f:aa:bb:cc";
  p.ports = {9100};
  Device pd = describe_device("192.168.1.40", p);
  CHECK(pd.kind == "printer" && !pd.candidate && contains(pd.note, "非训练目标"),
        "describe 默认隐藏打印机");

  DescribeOptions ph;
  ph.mac = "8c:85:90:aa:bb:cc";
  Device phd = describe_device("192.168.1.41", ph);
  CHECK(phd.kind == "apple" && !phd.candidate && !phd.deployable,
        "describe 默认隐藏手机");

  Device ud = describe_device("192.168.1.50", DescribeOptions{});
  CHECK(ud.name == "未命名设备" && ud.kind == "unknown" && !ud.candidate &&
            ud.ports.empty() && ud.name != ud.ip,
        "describe 未知设备默认名称");

  DescribeOptions vd;
  vd.mac = "00:14:22:aa:bb:cc";
  Device vdev = describe_device("192.168.1.60", vd);
  CHECK(vdev.name == "Dell 设备" && vdev.candidate && vdev.channel == "manual",
        "describe 缺少主机名时用厂商命名");

  DescribeOptions so;
  so.ports = {445, 22, 22};
  Device sd = describe_device("192.168.1.80", so);
  CHECK(sd.ports.size() == 2 && sd.ports[0] == 22 && sd.ports[1] == 445,
        "describe 端口排序去重");

  Cidr net = parse_cidr("192.168.1.0/24");
  CHECK(net.bits == 24 && net.size == 256, "parseCidr 192.168.1.0/24");
  CHECK(is_private_ip("192.168.1.10") && is_private_ip("10.0.0.5") &&
            is_private_ip("172.16.0.1") && !is_private_ip("8.8.8.8") &&
            !is_private_ip("127.0.0.1"),
        "私有网段判断");
  CHECK(!is_valid_ipv4("192.168.1.999"), "isValidIpv4 拒绝越界");
}

static void test_deployer() {
  DeployConfig def;
  CHECK(def.master_port == 47820 && def.hidden == 32 &&
            def.token == DEFAULT_TOKEN,
        "DeployConfig 默认值");
  CHECK(sh_quote("a'b") == "'a'\\''b'", "shQuote 转义");
  CHECK(ps_quote("a'b") == "'a''b'", "psQuote 转义");

  DeployConfig cfg;
  cfg.master_host = "192.168.1.10";
  cfg.token = "secret";
  std::string posix = posix_script(cfg);
  CHECK(starts_with(posix, "#!/usr/bin/env sh"), "POSIX 脚本 shebang");
  CHECK(contains(posix, "MASTER='192.168.1.10'") && contains(posix, "TOKEN='secret'"),
        "POSIX 脚本写入 Master 与令牌");
  CHECK(contains(posix, "worker --master \"$MASTER\"") &&
            contains(posix, "--token \"$TOKEN\""),
        "POSIX 脚本启动 Worker");
  CHECK(!contains(posix, "node ") && !contains(posix, "git clone") &&
            !contains(posix, "python") && !contains(posix, "pip install"),
        "POSIX 脚本不依赖 Node/git/Python");
  CHECK(contains(posix, "mahe-$OS-$ARCH"), "POSIX 脚本按平台下载单二进制");

  std::string win = windows_script(cfg);
  CHECK(contains(win, "Invoke-WebRequest") && contains(win, "mahe-windows-") &&
            contains(win, "'worker'") && !contains(win, "node "),
        "Windows 脚本下载单二进制并启动 Worker");
  CHECK(starts_with(script_for(cfg, "posix"), "#!/usr/bin/env sh") &&
            contains(script_for(cfg, "windows"), "Invoke-WebRequest") &&
            contains(script_for(cfg, "ps1"), "Invoke-WebRequest"),
        "scriptFor 按平台分派");
  CHECK(ends_with(download_url_for(cfg, "linux-x86_64"), "/mahe-linux-x86_64") &&
            ends_with(download_url_for(cfg, "windows-x86_64"),
                     "/mahe-windows-x86_64.exe"),
        "downloadUrlFor 生成下载地址");
}

static Device make_dev(const std::string& name, const std::string& ip,
                       const std::string& channel, bool deployable, bool mahe,
                       bool candidate) {
  Device d;
  d.name = name;
  d.ip = ip;
  d.type = "Linux / Unix 主机";
  d.channel = channel;
  d.deployable = deployable;
  d.mahe = mahe;
  d.candidate = candidate;
  d.vendor = "Dell";
  d.note = "note";
  return d;
}

static void test_auto_deploy() {
  std::vector<Device> devices = {
      make_dev("pc-ssh", "192.168.1.10", "ssh", true, false, true),
      make_dev("pc-mahe", "192.168.1.11", "ssh", true, true, true),
      make_dev("pc-manual", "192.168.1.12", "manual", false, false, true),
      make_dev("pc-winrm", "192.168.1.13", "winrm", false, false, true),
      make_dev("printer", "192.168.1.14", "none", false, false, false),
  };
  auto targets = select_deploy_targets(devices);
  CHECK(targets.size() == 1 && targets[0].ip == "192.168.1.10",
        "selectDeployTargets 只选 SSH 可部署且未运行 MAHE 的设备");
  auto with_mahe = select_deploy_targets(devices, true);
  CHECK(with_mahe.size() == 2 && with_mahe[1].ip == "192.168.1.11",
        "selectDeployTargets includeMahe 包含已运行 MAHE 的设备");
  CHECK(select_deploy_targets({}).empty(), "selectDeployTargets 空列表");
}

static void test_cli() {
  Opts opts = parse_args({"--role", "worker", "--master", "192.168.1.10",
                          "--rounds=5", "-t"});
  CHECK(opts.get("role") == "worker" && opts.get("master") == "192.168.1.10" &&
            opts.get("rounds") == "5" && opts.flag("test"),
        "parseArgs 支持短选项、等号与带值选项");
  CHECK_THROWS(parse_args({"--master"}), "parseArgs 缺少参数值抛异常");

  Opts empty = parse_args({});
  Settings s = base_settings(empty);
  CHECK(s.dataset == DEFAULT_DATASET_ID && s.rounds == 20 &&
            s.k_steps == 20 && s.batch == 64 && s.lr == 0.5 &&
            s.min_workers == 1 && ends_with(s.model_path, ".npz"),
        "baseSettings 与默认值");
  CHECK(validate_settings(s).empty(), "validateSettings 默认合法");
  Settings bad = s;
  bad.rounds = 0;
  CHECK(contains(validate_settings(bad), "rounds"), "validateSettings rounds 边界");
  bad = s;
  bad.k_steps = 99999;
  CHECK(contains(validate_settings(bad), "k_steps"), "validateSettings k_steps 边界");
  bad = s;
  bad.batch = 0;
  CHECK(contains(validate_settings(bad), "batch"), "validateSettings batch 边界");
  bad = s;
  bad.lr = 0;
  CHECK(contains(validate_settings(bad), "lr"), "validateSettings lr 边界");
  bad = s;
  bad.min_workers = 0;
  CHECK(contains(validate_settings(bad), "min_workers"),
        "validateSettings min_workers 边界");
  bad = s;
  bad.dataset = "nope";
  CHECK(contains(validate_settings(bad), "数据集"), "validateSettings 数据集校验");

  Device d = make_dev("DESKTOP-ABC", "192.168.1.20", "ssh", true, false, true);
  d.type = "Windows 主机";
  d.mac = "00:14:22:aa:bb:cc";
  auto table = format_device_table({d});
  CHECK(table.size() == 3 && contains(table[2], "DESKTOP-ABC") &&
            contains(table[2], "Windows 主机") &&
            contains(table[2], "192.168.1.20"),
        "formatDeviceTable 展示主机名与类型");

  std::string help = help_text();
  bool has_all = true;
  for (const char* w : {"console", "train", "worker", "scan", "deploy",
                        "datasets", "ask", "--no-auto-deploy", "--join-timeout"})
    if (!contains(help, w)) has_all = false;
  CHECK(has_all, "helpText 覆盖主要子命令与选项");

  Opts o = parse_args({});
  CHECK(auto_deploy_enabled(o), "autoDeployEnabled 默认开启");
  o = parse_args({"--test"});
  CHECK(!auto_deploy_enabled(o), "autoDeployEnabled --test 关闭");
  o = parse_args({"--no-auto-deploy"});
  CHECK(!auto_deploy_enabled(o), "autoDeployEnabled --no-auto-deploy 关闭");
  o = parse_args({"--test", "--auto-deploy"});
  CHECK(auto_deploy_enabled(o), "autoDeployEnabled --auto-deploy 覆盖 --test");
  o = parse_args({"--no-auto-deploy", "--auto-deploy"});
  CHECK(!auto_deploy_enabled(o), "autoDeployEnabled --no-auto-deploy 优先");
  o = parse_args({"--no-auto-deploy", "--join-timeout", "90"});
  CHECK(o.flag("no-auto-deploy") && o.get("join-timeout") == "90",
        "parseArgs 解析自动部署与入网超时选项");
}

static void test_community() {
  Json raw = Json::object();
  raw.set("id", Json::string("my-set"));
  raw.set("name", Json::string("我的数据集"));
  raw.set("generator", Json::string("gauss3"));
  raw.set("n_features", Json::integer(2));
  raw.set("n_classes", Json::integer(3));
  raw.set("size", Json::integer(300));
  raw.set("seed", Json::integer(1));
  raw.set("author", Json::string("alice"));
  DatasetSpec spec;
  CHECK(validate_community_spec(raw, spec) && spec.id == "community:my-set" &&
            spec.source == "community" && spec.author == "alice",
        "community validate 合法描述符");
  Json evil = Json::object();
  evil.set("generator", Json::string("evil"));
  evil.set("size", Json::integer(10));
  DatasetSpec bad;
  CHECK(!validate_community_spec(evil, bad) &&
            !validate_community_spec(Json(), bad),
        "community validate 跳过非法条目");
  CatalogInfo info = catalog_info("");
  CHECK(!info.configured && info.datasets.size() >= 3 &&
            info.datasets[0].id == "builtin:spiral3",
        "catalog 无社区地址时返回内置目录");
}

static void test_agent() {
  AgentStatus st = agent_status();
  CHECK(st.provider == "deepseek" && !st.model.empty() && !st.base_url.empty() &&
            !st.hint.empty(),
        "agent status 字段完整");
}

static void test_master_worker_end_to_end() {
  CoreNode master_core;
  MasterConfig mc;
  mc.cluster_name = "test";
  mc.token = "secret";
  mc.tcp_port = 47930;
  mc.udp_port = 47931;
  mc.enable_beacon = false;
  CHECK(master_core.start_master(mc), "端到端：master 启动");

  DatasetSpec spec = normalize_spec("builtin:gauss3");
  spec.size = 120;
  const int hidden = 8;
  MasterNode master(master_core, hidden, spec);

  CoreNode worker_core;
  WorkerNode worker(worker_core, hidden, 0);
  WorkerConfig wc;
  wc.node_name = "w1";
  wc.token = "secret";
  wc.master_host = "127.0.0.1";
  wc.master_port = 47930;
  wc.score = 1.0;
  wc.heartbeat_ms = 1000;
  CHECK(worker_core.start_worker(wc), "端到端：worker 启动");

  for (int i = 0; i < 100 && master_core.scheduler().alive_count() < 1; ++i)
    sleep_ms(20);
  for (int i = 0; i < 100 && worker_core.self_id() == 0; ++i) sleep_ms(20);
  CHECK(master_core.scheduler().alive_count() == 1 && worker_core.self_id() != 0,
        "端到端：worker 入网并分配 node_id");

  TrainOptions to;
  to.rounds = 2;
  to.k_steps = 2;
  to.batch = 8;
  to.lr = 0.5;
  to.min_workers = 1;
  to.ckpt_path = "mahe_e2e_ckpt.npz";
  to.ckpt_every = 1;
  to.has_dataset = false;
  to.wait_timeout_s = 15.0;
  bool ok = master.train(to);
  CHECK(ok, "端到端：训练完成");
  CHECK(master.current_round() == 2, "端到端：完成 2 轮聚合");
  CHECK(file_exists("mahe_e2e_ckpt.npz"), "端到端：检查点已保存");
  CHECK(master.params().size() == static_cast<size_t>(2 * hidden + hidden +
                                                      hidden * 3 + 3),
        "端到端：参数向量尺寸正确");

  std::error_code ec;
  std::filesystem::remove("mahe_e2e_ckpt.npz", ec);
  worker_core.stop();
  master_core.stop();
  CHECK(true, "端到端：优雅停止");
}

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  test_json();
  test_rng();
  test_data();
  test_model();
  test_wire();
  test_npz();
  test_lan_scan();
  test_deployer();
  test_auto_deploy();
  test_cli();
  test_community();
  test_agent();
  test_master_worker_end_to_end();
  std::printf(g_fail == 0 ? "\n全部通过\n" : "\n%d 项失败\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
