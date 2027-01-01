// 子端部署：单二进制方案（无需 git / Node / 编译器 / Python）。
// SSH 部署优先把本机可执行文件直接推到目标机；跨平台时回退到预编译二进制下载。
#pragma once

#include <functional>
#include <string>

namespace mahe {

inline constexpr const char* DEFAULT_TOKEN = "mahe-demo-token";
inline constexpr const char* DEFAULT_DOWNLOAD_BASE =
    "https://github.com/MaherJon/distributed-ai-training-framework/releases/latest/download";

struct DeployConfig {
  std::string master_host = "127.0.0.1";
  int master_port = 47820;
  std::string token = DEFAULT_TOKEN;
  int hidden = 32;
  std::string download_base = DEFAULT_DOWNLOAD_BASE;
};

struct DeployOptions {
  std::string user;
  std::string key_path;
  std::function<void(const std::string&)> on_log;
  int timeout_ms = 1800000;
};

std::string sh_quote(const std::string& value);
std::string ps_quote(const std::string& value);
std::string download_url_for(const DeployConfig& cfg,
                             const std::string& platform);
std::string posix_script(const DeployConfig& cfg);
std::string windows_script(const DeployConfig& cfg);
std::string script_for(const DeployConfig& cfg, const std::string& platform);
std::string manual_hint(const DeployConfig& cfg);

// 通过 SSH 部署并启动 Worker；返回远端退出码（255 = SSH 认证/连接失败，-1 = 本机缺少 ssh）
int run_ssh_deploy(const std::string& host, const DeployConfig& cfg,
                   const DeployOptions& opts);

}  // namespace mahe
