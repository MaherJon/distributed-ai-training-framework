// MAHE 命令行控制台（单二进制）：交互式控制台 + 无界面子命令。
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "lan_scan.hpp"

namespace mahe {

inline constexpr const char* MAHE_VERSION = "0.2.0";
inline constexpr int TCP_PORT = 47820;
inline constexpr int UDP_PORT = 47821;
inline constexpr int DEFAULT_JOIN_TIMEOUT = 60;

struct Opts {
  std::map<std::string, std::string> values;
  std::set<std::string> flags;
  std::vector<std::string> pos;

  bool has(const std::string& key) const {
    return values.count(key) > 0 || flags.count(key) > 0;
  }
  bool flag(const std::string& key) const { return flags.count(key) > 0; }
  std::string get(const std::string& key, const std::string& def = "") const;
};

Opts parse_args(const std::vector<std::string>& argv);

struct Settings {
  std::string dataset;
  std::string dataset_name;
  std::string model_path;
  int rounds = 20;
  int k_steps = 20;
  int batch = 64;
  double lr = 0.5;
  int min_workers = 1;
  int hidden = 32;
};

Settings base_settings(const Opts& opts);
std::string validate_settings(const Settings& s);  // 空串表示合法
bool auto_deploy_enabled(const Opts& opts);
std::vector<std::string> format_device_table(const std::vector<Device>& devices);
std::string help_text();

int run_cli(const std::vector<std::string>& argv);

}  // namespace mahe
