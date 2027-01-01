// MAHE 基础工具：字符串 / 时间 / 文件 / 路径 / 子进程（跨平台）。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mahe {

std::string trim(const std::string& s);
std::string to_lower(std::string s);
bool starts_with(const std::string& s, const std::string& p);
bool ends_with(const std::string& s, const std::string& p);
std::vector<std::string> split(const std::string& s, char delim);
std::vector<std::string> split_ws(const std::string& s);
std::string join(const std::vector<std::string>& v, const std::string& sep);
std::string replace_all(std::string s, const std::string& from,
                        const std::string& to);
std::string fmt(const char* format, ...);

void sleep_ms(int ms);
uint64_t now_ms();   // 单调时钟（毫秒）
uint64_t wall_ms();  // Unix 时间（毫秒）
std::string hms_now();

std::string env_or(const std::string& key, const std::string& def);
std::string self_exe_path();
bool file_exists(const std::string& path);
bool read_file(const std::string& path, std::string& out);
bool write_file(const std::string& path, const std::string& data);
bool mkdirs(const std::string& path);
std::string path_absolute(const std::string& p);
std::string path_dirname(const std::string& p);
std::string path_join(const std::string& a, const std::string& b);
bool path_has_extension(const std::string& p);
std::string home_dir();
std::string host_platform();  // 例：windows-x86_64 / linux-x86_64 / darwin-aarch64
int current_pid();
std::string find_in_path(const std::string& exe);
bool stdin_is_tty();
bool stdout_is_tty();
bool set_executable(const std::string& path);

struct ProcessResult {
  int exit_code = -1;
  bool timed_out = false;
  bool started = false;
  std::string output;
};

// 子进程：管道 stdin/stdout/stderr，逐行回调输出（stdout 与 stderr 合并回调）。
class ChildProcess {
 public:
  struct Impl;
  ChildProcess();
  ~ChildProcess();
  ChildProcess(const ChildProcess&) = delete;
  ChildProcess& operator=(const ChildProcess&) = delete;

  bool start(const std::vector<std::string>& argv, const std::string* stdin_data,
             std::function<void(const std::string&)> on_line);
  // timeout_ms: <0 无限等待；0 仅轮询；>0 最多等待该毫秒数
  bool wait_for(int timeout_ms);
  int wait();
  void kill();
  bool running();
  int exit_code();

 private:
  std::unique_ptr<Impl> impl_;
};

ProcessResult run_process(const std::vector<std::string>& argv,
                          const std::string* stdin_data = nullptr,
                          std::function<void(const std::string&)> on_line =
                              nullptr,
                          int timeout_ms = 0);

}  // namespace mahe
