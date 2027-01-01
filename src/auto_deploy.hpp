// 自动发现并部署合格子端：扫描局域网 → 选出开放 SSH 的候选设备 →
// 并发执行部署（推送单文件二进制并后台启动 Worker）。
// 不猜测密码：SSH 使用 BatchMode，只有已配置免密登录（密钥/agent）的设备会成功。
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "deployer.hpp"
#include "lan_scan.hpp"

namespace mahe {

inline constexpr int AUTO_DEPLOY_CONCURRENCY = 3;

struct DeployResult {
  std::string ip;
  std::string name;
  bool ok = false;
  int code = -1;
  std::string error;
};

struct AutoDeployOptions {
  std::string subnet;
  std::string user;
  std::string key;
  DeployConfig cfg;
  int concurrency = AUTO_DEPLOY_CONCURRENCY;
  std::function<void(const std::string&)> on_log;
};

struct AutoDeploySummary {
  std::vector<Device> devices;
  std::vector<Device> targets;
  std::vector<DeployResult> results;
  int deployed = 0;
};

std::vector<Device> select_deploy_targets(const std::vector<Device>& devices,
                                          bool include_mahe = false);
std::vector<DeployResult> deploy_all(const std::vector<Device>& targets,
                                     const AutoDeployOptions& opts);
AutoDeploySummary auto_deploy_workers(const AutoDeployOptions& opts);

}  // namespace mahe
