#include "auto_deploy.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace mahe {

std::vector<Device> select_deploy_targets(const std::vector<Device>& devices,
                                          bool include_mahe) {
  std::vector<Device> out;
  for (const auto& d : devices) {
    if (d.channel != "ssh" || !d.deployable) continue;
    if (d.mahe && !include_mahe) continue;
    out.push_back(d);
  }
  return out;
}

std::vector<DeployResult> deploy_all(const std::vector<Device>& targets,
                                     const AutoDeployOptions& opts) {
  auto log = [&](const std::string& text) {
    if (opts.on_log) opts.on_log(text);
  };
  std::vector<DeployResult> results(targets.size());
  if (targets.empty()) return results;

  std::atomic<size_t> next{0};
  std::mutex log_mtx;
  auto safe_log = [&](const std::string& text) {
    std::lock_guard<std::mutex> lk(log_mtx);
    log(text);
  };
  int count = static_cast<int>(std::min<size_t>(
      static_cast<size_t>(std::max(1, opts.concurrency)), targets.size()));
  std::vector<std::thread> threads;
  threads.reserve(static_cast<size_t>(count));
  for (int w = 0; w < count; ++w) {
    threads.emplace_back([&] {
      for (;;) {
        size_t i = next.fetch_add(1);
        if (i >= targets.size()) return;
        const Device& dev = targets[i];
        safe_log("[AUTO] 安装训练后端：" + dev.name + "（" + dev.ip + "）…");
        DeployOptions dopts;
        dopts.user = opts.user;
        dopts.key_path = opts.key;
        dopts.on_log = [&](const std::string& text) {
          safe_log("[" + dev.ip + "] " + text);
        };
        int rc = -1;
        std::string error;
        try {
          rc = run_ssh_deploy(dev.ip, opts.cfg, dopts);
        } catch (const std::exception& e) {
          error = e.what();
          safe_log("[AUTO] " + dev.ip + " 部署失败：" + error);
        }
        DeployResult r;
        r.ip = dev.ip;
        r.name = dev.name;
        r.ok = rc == 0;
        r.code = rc;
        r.error = error;
        results[i] = r;
        if (rc == 0) {
          safe_log("[AUTO] " + dev.name + "（" + dev.ip +
                   "）训练后端已安装并启动");
        } else {
          safe_log("[AUTO] " + dev.name + "（" + dev.ip +
                   "）部署未成功（code=" + std::to_string(rc) + "）");
        }
      }
    });
  }
  for (auto& t : threads) t.join();
  return results;
}

AutoDeploySummary auto_deploy_workers(const AutoDeployOptions& opts) {
  auto log = [&](const std::string& text) {
    if (opts.on_log) opts.on_log(text);
  };
  AutoDeploySummary summary;
  log("[AUTO] 正在自动检测局域网内符合要求的设备…");
  ScanOptions sopts;
  sopts.subnet = opts.subnet;
  sopts.on_log = [&](const std::string& kind, const std::string& text) {
    log("[" + kind + "] " + text);
  };
  try {
    summary.devices = scan_devices(sopts);
  } catch (const std::exception& e) {
    log(std::string("[AUTO] 扫描失败：") + e.what());
    return summary;
  }

  summary.targets = select_deploy_targets(summary.devices);
  int running_mahe = 0, candidates = 0;
  for (const auto& d : summary.devices) {
    if (d.mahe) ++running_mahe;
    if (d.candidate) ++candidates;
  }
  std::string msg = "[AUTO] 扫描完成：在线候选 " + std::to_string(candidates) +
                    " 台，其中可自动部署 " +
                    std::to_string(summary.targets.size()) + " 台";
  if (running_mahe > 0)
    msg += "，已运行 MAHE " + std::to_string(running_mahe) + " 台";
  log(msg);

  if (summary.targets.empty()) return summary;

  for (const auto& t : summary.targets) {
    log("[AUTO] 合格设备：" + t.name + "（" + t.type + "）· " + t.ip + " · " +
        (t.vendor.empty() ? std::string("厂商未知") : t.vendor) + " · " +
        t.note);
  }

  summary.results = deploy_all(summary.targets, opts);
  for (const auto& r : summary.results)
    if (r.ok) ++summary.deployed;
  log("[AUTO] 自动部署完成：成功 " + std::to_string(summary.deployed) + "/" +
      std::to_string(summary.targets.size()) + " 台");
  return summary;
}

}  // namespace mahe
