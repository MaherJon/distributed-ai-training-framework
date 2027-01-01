#include "deployer.hpp"

#include <vector>

#include "util.hpp"

namespace mahe {

std::string sh_quote(const std::string& value) {
  std::string out = "'";
  for (char c : value) {
    if (c == '\'')
      out += "'\\''";
    else
      out.push_back(c);
  }
  out.push_back('\'');
  return out;
}

std::string ps_quote(const std::string& value) {
  std::string out = "'";
  for (char c : value) {
    if (c == '\'')
      out += "''";
    else
      out.push_back(c);
  }
  out.push_back('\'');
  return out;
}

std::string download_url_for(const DeployConfig& cfg,
                             const std::string& platform) {
  std::string base = cfg.download_base;
  while (!base.empty() && base.back() == '/') base.pop_back();
  std::string ext = starts_with(platform, "windows") ? ".exe" : "";
  return base + "/mahe-" + platform + ext;
}

std::string posix_script(const DeployConfig& cfg) {
  std::string s;
  s += "#!/usr/bin/env sh\n";
  s += "# MAHE Worker 自动部署脚本（单二进制，零运行时依赖；由 Master 生成，可重复执行）\n";
  s += "set -eu\n\n";
  s += "MASTER=" + sh_quote(cfg.master_host) + "\n";
  s += "PORT=" + std::to_string(cfg.master_port) + "\n";
  s += "TOKEN=" + sh_quote(cfg.token) + "\n";
  s += "HIDDEN=" + std::to_string(cfg.hidden) + "\n";
  s += "BASE=" + sh_quote(cfg.download_base) + "\n\n";
  s += "echo \"[MAHE] 目标机：$(uname -s) $(uname -m)\"\n";
  s += "UNAME_S=$(uname -s | tr 'A-Z' 'a-z')\n";
  s += "UNAME_M=$(uname -m)\n";
  s += "case \"$UNAME_M\" in\n";
  s += "  x86_64|amd64) ARCH=x86_64 ;;\n";
  s += "  aarch64|arm64) ARCH=aarch64 ;;\n";
  s += "  *) echo \"[ERROR] 不支持的架构：$UNAME_M\"; exit 1 ;;\n";
  s += "esac\n";
  s += "case \"$UNAME_S\" in\n";
  s += "  linux) OS=linux ;;\n";
  s += "  darwin) OS=darwin ;;\n";
  s += "  *) echo \"[ERROR] 不支持的平台：$UNAME_S\"; exit 1 ;;\n";
  s += "esac\n";
  s += "BIN=\"$HOME/.mahe/bin/mahe\"\n";
  s += "LOGDIR=\"$HOME/.mahe/logs\"\n";
  s += "mkdir -p \"$HOME/.mahe/bin\" \"$LOGDIR\"\n";
  s += "URL=\"$BASE/mahe-$OS-$ARCH\"\n";
  s += "echo \"[MAHE] 下载训练后端：$URL\"\n";
  s += "if command -v curl >/dev/null 2>&1; then\n";
  s += "  curl -fsSL \"$URL\" -o \"$BIN\"\n";
  s += "elif command -v wget >/dev/null 2>&1; then\n";
  s += "  wget -qO \"$BIN\" \"$URL\"\n";
  s += "else\n";
  s += "  echo \"[ERROR] 需要 curl 或 wget 下载预编译二进制，也可直接复制 mahe 二进制到目标机\"; exit 1\n";
  s += "fi\n";
  s += "chmod +x \"$BIN\"\n";
  s += "if [ -f \"$LOGDIR/worker.pid\" ]; then\n";
  s += "  kill \"$(cat \"$LOGDIR/worker.pid\")\" 2>/dev/null || true\n";
  s += "fi\n";
  s += "echo \"[MAHE] 启动 Worker…\"\n";
  s += "nohup \"$BIN\" worker --master \"$MASTER\" --master-port \"$PORT\" --token \"$TOKEN\" --hidden \"$HIDDEN\" \\\n";
  s += "  >\"$LOGDIR/worker.log\" 2>&1 &\n";
  s += "echo $! > \"$LOGDIR/worker.pid\"\n";
  s += "echo \"[OK] Worker 已启动，pid=$(cat \"$LOGDIR/worker.pid\")\"\n";
  s += "echo \"[OK] 日志：$LOGDIR/worker.log\"\n";
  return s;
}

std::string windows_script(const DeployConfig& cfg) {
  std::string s;
  s += "# MAHE Worker 自动部署脚本（单二进制，零运行时依赖；由 Master 生成，可重复执行）\n";
  s += "$ErrorActionPreference = 'Stop'\n";
  s += "$Master = " + ps_quote(cfg.master_host) + "\n";
  s += "$Port = " + std::to_string(cfg.master_port) + "\n";
  s += "$Token = " + ps_quote(cfg.token) + "\n";
  s += "$Hidden = " + std::to_string(cfg.hidden) + "\n";
  s += "$Base = " + ps_quote(cfg.download_base) + "\n";
  s += "Write-Host \"[MAHE] 目标机：Windows $([Environment]::OSVersion.VersionString)\"\n";
  s += "$Arch = if ([Environment]::Is64BitOperatingSystem) { 'x86_64' } else { 'x86' }\n";
  s += "$Url = \"$Base/mahe-windows-$Arch.exe\"\n";
  s += "$Dir = Join-Path $env:USERPROFILE '.mahe\\bin'\n";
  s += "$LogDir = Join-Path $env:USERPROFILE '.mahe\\logs'\n";
  s += "New-Item -ItemType Directory -Force $Dir, $LogDir | Out-Null\n";
  s += "$Bin = Join-Path $Dir 'mahe.exe'\n";
  s += "Write-Host \"[MAHE] 下载训练后端：$Url\"\n";
  s += "Invoke-WebRequest -Uri $Url -OutFile $Bin\n";
  s += "$PidFile = Join-Path $LogDir 'worker.pid'\n";
  s += "if (Test-Path $PidFile) { try { Stop-Process -Id ([int](Get-Content $PidFile)) -Force -ErrorAction SilentlyContinue } catch {} }\n";
  s += "Write-Host \"[MAHE] 启动 Worker…\"\n";
  s += "$p = Start-Process -WindowStyle Hidden -FilePath $Bin -ArgumentList @(\n";
  s += "  'worker', '--master', $Master, '--master-port', \"$Port\", '--token', $Token, '--hidden', \"$Hidden\"\n";
  s += ") -RedirectStandardOutput (Join-Path $LogDir 'worker.out.log') -RedirectStandardError (Join-Path $LogDir 'worker.err.log') -PassThru\n";
  s += "Set-Content -Path $PidFile -Value $p.Id\n";
  s += "Write-Host \"[OK] Worker 已启动，pid=$($p.Id)，日志目录：$LogDir\"\n";
  return s;
}

std::string script_for(const DeployConfig& cfg, const std::string& platform) {
  std::string p = to_lower(platform.empty() ? "posix" : platform);
  if (p == "windows" || p == "win" || p == "powershell" || p == "ps1")
    return windows_script(cfg);
  return posix_script(cfg);
}

std::string manual_hint(const DeployConfig& cfg) {
  return "手动部署：执行 `mahe deploy --script posix|windows` 生成脚本，复制到目标机执行；\n"
         "脚本会下载预编译的单文件二进制（零运行时依赖）并后台启动 Worker；\n"
         "也可以直接把本机的 mahe 可执行文件复制到目标机运行：mahe worker --master " +
         cfg.master_host + " --master-port " + std::to_string(cfg.master_port) +
         " --token " + cfg.token;
}

namespace {

std::string normalize_remote_platform(const std::string& uname_s,
                                      const std::string& uname_m) {
  std::string os = to_lower(trim(uname_s));
  std::string arch = to_lower(trim(uname_m));
  std::string out_os, out_arch;
  if (starts_with(os, "linux"))
    out_os = "linux";
  else if (starts_with(os, "darwin"))
    out_os = "darwin";
  else
    return "";
  if (arch == "x86_64" || arch == "amd64")
    out_arch = "x86_64";
  else if (arch == "aarch64" || arch == "arm64")
    out_arch = "aarch64";
  else
    return "";
  return out_os + "-" + out_arch;
}

std::string start_command(const DeployConfig& cfg, const std::string& host) {
  std::string s;
  s += "set -eu; mkdir -p \"$HOME/.mahe/logs\"; ";
  s += "if [ -f \"$HOME/.mahe/logs/worker.pid\" ]; then kill \"$(cat \"$HOME/.mahe/logs/worker.pid\")\" 2>/dev/null || true; fi; ";
  s += "nohup \"$HOME/.mahe/bin/mahe\" worker --master " + sh_quote(cfg.master_host) +
       " --master-port " + std::to_string(cfg.master_port) + " --token " +
       sh_quote(cfg.token) + " --hidden " + std::to_string(cfg.hidden) +
       " --name " + sh_quote(host) +
       " > \"$HOME/.mahe/logs/worker.log\" 2>&1 & ";
  s += "echo $! > \"$HOME/.mahe/logs/worker.pid\"; ";
  s += "echo \"[OK] Worker 已启动，pid=$(cat \"$HOME/.mahe/logs/worker.pid\")\"";
  return s;
}

}  // namespace

int run_ssh_deploy(const std::string& host, const DeployConfig& cfg,
                   const DeployOptions& opts) {
  auto log = [&](const std::string& text) {
    if (opts.on_log) opts.on_log(text);
  };

  std::string ssh = find_in_path("ssh");
  if (ssh.empty()) {
    log("[ERROR] 本机未找到 ssh 客户端，请改用手动部署脚本");
    return -1;
  }
  std::string target = opts.user.empty() ? host : opts.user + "@" + host;
  std::vector<std::string> base = {ssh, "-o", "BatchMode=yes", "-o",
                                   "StrictHostKeyChecking=accept-new", "-o",
                                   "ConnectTimeout=8"};
  if (!opts.key_path.empty()) {
    std::string key = opts.key_path;
    if (!key.empty() && key[0] == '~') key = home_dir() + key.substr(1);
    base.push_back("-i");
    base.push_back(key);
  }
  base.push_back(target);

  // 1) 探测远端平台
  std::string probe_cmd = "uname -s 2>/dev/null; uname -m 2>/dev/null";
  std::vector<std::string> probe_argv = base;
  probe_argv.push_back(probe_cmd);
  log("$ ssh " + target + " uname -s; uname -m");
  ProcessResult probe = run_process(probe_argv, nullptr, nullptr, 15000);
  if (probe.exit_code == 255) {
    log("[ERROR] SSH 连接或认证失败：请确认目标机已安装 SSH 服务，且 Master 已配置免密登录（ssh-copy-id）");
    return 255;
  }
  auto lines = split(probe.output, '\n');
  std::string remote_platform;
  if (lines.size() >= 2)
    remote_platform = normalize_remote_platform(lines[0], lines[1]);
  bool same_platform = remote_platform.empty() ||
                       remote_platform == host_platform();

  if (same_platform) {
    // 2a) 直接把本机可执行文件推过去（零依赖、最快）
    std::string self = self_exe_path();
    std::string bin;
    if (self.empty() || !read_file(self, bin)) {
      log("[ERROR] 读取本机可执行文件失败，无法推送训练后端");
      return -1;
    }
    std::vector<std::string> push_argv = base;
    push_argv.push_back(
        "mkdir -p \"$HOME/.mahe/bin\" \"$HOME/.mahe/logs\" && "
        "cat > \"$HOME/.mahe/bin/mahe.new\" && "
        "chmod +x \"$HOME/.mahe/bin/mahe.new\" && "
        "mv \"$HOME/.mahe/bin/mahe.new\" \"$HOME/.mahe/bin/mahe\" && "
        "echo \"[OK] 训练后端已推送：" + std::to_string(bin.size()) + " 字节\"");
    log("$ ssh " + target + " < mahe 二进制（" + std::to_string(bin.size()) +
        " 字节）");
    ProcessResult push = run_process(
        push_argv, &bin, [&](const std::string& line) { log(line); },
        opts.timeout_ms);
    if (push.exit_code != 0) {
      log("[ERROR] 远端部署失败，退出码 " + std::to_string(push.exit_code));
      return push.exit_code;
    }
  } else {
    // 2b) 跨平台：目标机下载对应平台的预编译二进制
    std::string url = download_url_for(cfg, remote_platform);
    std::string cmd =
        "set -eu; mkdir -p \"$HOME/.mahe/bin\" \"$HOME/.mahe/logs\"; "
        "URL=" + sh_quote(url) + "; BIN=\"$HOME/.mahe/bin/mahe\"; "
        "echo \"[MAHE] 下载训练后端：$URL\"; "
        "if command -v curl >/dev/null 2>&1; then curl -fsSL \"$URL\" -o \"$BIN\"; "
        "elif command -v wget >/dev/null 2>&1; then wget -qO \"$BIN\" \"$URL\"; "
        "else echo \"[ERROR] 目标机缺少 curl/wget，无法下载预编译二进制\"; exit 1; fi; "
        "chmod +x \"$BIN\"";
    std::vector<std::string> dl_argv = base;
    dl_argv.push_back(cmd);
    log("$ ssh " + target + " download " + url);
    ProcessResult dl = run_process(
        dl_argv, nullptr, [&](const std::string& line) { log(line); },
        opts.timeout_ms);
    if (dl.exit_code != 0) {
      log("[ERROR] 远端部署失败，退出码 " + std::to_string(dl.exit_code));
      return dl.exit_code;
    }
  }

  // 3) 启动 Worker
  std::vector<std::string> start_argv = base;
  start_argv.push_back(start_command(cfg, host));
  log("$ ssh " + target + " start worker");
  ProcessResult st = run_process(
      start_argv, nullptr, [&](const std::string& line) { log(line); },
      opts.timeout_ms);
  if (st.exit_code == 255) {
    log("[ERROR] SSH 连接或认证失败");
    return 255;
  }
  if (st.exit_code != 0) {
    log("[ERROR] 远端部署失败，退出码 " + std::to_string(st.exit_code));
    return st.exit_code;
  }
  log("[OK] 远端部署完成，Worker 应在数秒内入网");
  return 0;
}

}  // namespace mahe
