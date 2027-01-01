#include "util.hpp"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace fs = std::filesystem;

namespace mahe {

std::string trim(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n'))
    ++b;
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' ||
                   s[e - 1] == '\n'))
    --e;
  return s.substr(b, e - b);
}

std::string to_lower(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return s;
}

bool starts_with(const std::string& s, const std::string& p) {
  return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

bool ends_with(const std::string& s, const std::string& p) {
  return s.size() >= p.size() &&
         s.compare(s.size() - p.size(), p.size(), p) == 0;
}

std::vector<std::string> split(const std::string& s, char delim) {
  std::vector<std::string> out;
  size_t pos = 0;
  for (;;) {
    size_t next = s.find(delim, pos);
    if (next == std::string::npos) {
      out.push_back(s.substr(pos));
      break;
    }
    out.push_back(s.substr(pos, next - pos));
    pos = next + 1;
  }
  return out;
}

std::vector<std::string> split_ws(const std::string& s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' ||
                            s[i] == '\n'))
      ++i;
    size_t b = i;
    while (i < s.size() && !(s[i] == ' ' || s[i] == '\t' || s[i] == '\r' ||
                             s[i] == '\n'))
      ++i;
    if (i > b) out.push_back(s.substr(b, i - b));
  }
  return out;
}

std::string join(const std::vector<std::string>& v, const std::string& sep) {
  std::string out;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) out += sep;
    out += v[i];
  }
  return out;
}

std::string replace_all(std::string s, const std::string& from,
                        const std::string& to) {
  if (from.empty()) return s;
  size_t pos = 0;
  while ((pos = s.find(from, pos)) != std::string::npos) {
    s.replace(pos, from.size(), to);
    pos += to.size();
  }
  return s;
}

std::string fmt(const char* format, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, format);
  std::vsnprintf(buf, sizeof(buf), format, ap);
  va_end(ap);
  return std::string(buf);
}

void sleep_ms(int ms) {
  if (ms <= 0) return;
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

uint64_t now_ms() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

uint64_t wall_ms() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

std::string hms_now() {
  uint64_t ms = wall_ms();
  uint64_t sec = ms / 1000;
  int h = static_cast<int>((sec / 3600) % 24);
  int m = static_cast<int>((sec / 60) % 60);
  int s = static_cast<int>(sec % 60);
  return fmt("%02d:%02d:%02d", h, m, s);
}

std::string env_or(const std::string& key, const std::string& def) {
  const char* v = std::getenv(key.c_str());
  if (!v) return def;
  return std::string(v);
}

bool file_exists(const std::string& path) {
  std::error_code ec;
  return fs::is_regular_file(fs::path(path), ec);
}

bool read_file(const std::string& path, std::string& out) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  out.clear();
  char buf[8192];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
  std::fclose(f);
  return true;
}

bool write_file(const std::string& path, const std::string& data) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  size_t w = data.empty() ? 0 : std::fwrite(data.data(), 1, data.size(), f);
  std::fclose(f);
  return w == data.size();
}

bool mkdirs(const std::string& path) {
  if (path.empty()) return false;
  std::error_code ec;
  fs::create_directories(fs::path(path), ec);
  return !ec || fs::is_directory(fs::path(path));
}

std::string path_absolute(const std::string& p) {
  std::error_code ec;
  fs::path r = fs::absolute(fs::path(p), ec);
  if (ec) return p;
  return r.lexically_normal().string();
}

std::string path_dirname(const std::string& p) {
  return fs::path(p).parent_path().string();
}

std::string path_join(const std::string& a, const std::string& b) {
  return (fs::path(a) / fs::path(b)).string();
}

bool path_has_extension(const std::string& p) {
  return fs::path(p).has_extension();
}

std::string home_dir() {
#ifdef _WIN32
  std::string p = env_or("USERPROFILE", "");
  if (!p.empty()) return p;
  return env_or("HOME", ".");
#else
  std::string h = env_or("HOME", "");
  return h.empty() ? "." : h;
#endif
}

std::string host_platform() {
#if defined(_WIN32)
  std::string os = "windows";
#elif defined(__APPLE__)
  std::string os = "darwin";
#else
  std::string os = "linux";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
  std::string arch = "aarch64";
#elif defined(__x86_64__) || defined(_M_X64)
  std::string arch = "x86_64";
#else
  std::string arch = "unknown";
#endif
  return os + "-" + arch;
}

int current_pid() {
#ifdef _WIN32
  return static_cast<int>(GetCurrentProcessId());
#else
  return static_cast<int>(getpid());
#endif
}

bool stdin_is_tty() {
#ifdef _WIN32
  return _isatty(_fileno(stdin)) != 0;
#else
  return isatty(STDIN_FILENO) != 0;
#endif
}

bool stdout_is_tty() {
#ifdef _WIN32
  return _isatty(_fileno(stdout)) != 0;
#else
  return isatty(STDOUT_FILENO) != 0;
#endif
}

bool set_executable(const std::string& path) {
#ifndef _WIN32
  return chmod(path.c_str(), 0755) == 0;
#else
  (void)path;
  return true;
#endif
}

std::string self_exe_path() {
#ifdef _WIN32
  wchar_t buf[4096];
  DWORD n = GetModuleFileNameW(nullptr, buf, 4096);
  if (n == 0 || n >= 4096) return "";
  int len = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), nullptr, 0,
                                nullptr, nullptr);
  std::string out(static_cast<size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), &out[0], len,
                      nullptr, nullptr);
  return out;
#elif defined(__APPLE__)
  uint32_t size = 4096;
  std::vector<char> buf(size);
  if (_NSGetExecutablePath(buf.data(), &size) != 0) return "";
  return path_absolute(buf.data());
#else
  std::vector<char> buf(4096);
  ssize_t n = readlink("/proc/self/exe", buf.data(), buf.size() - 1);
  if (n <= 0) return "";
  buf[static_cast<size_t>(n)] = '\0';
  return std::string(buf.data());
#endif
}

std::string find_in_path(const std::string& exe) {
#ifdef _WIN32
  std::string path = env_or("PATH", "");
  std::string pathext = env_or("PATHEXT", ".EXE;.CMD;.BAT");
  std::vector<std::string> exts;
  exts.push_back("");
  for (auto& e : split(pathext, ';'))
    if (!e.empty()) exts.push_back(to_lower(e));
  for (auto& dir : split(path, ';')) {
    if (dir.empty()) continue;
    for (auto& ext : exts) {
      fs::path cand = fs::path(dir) / (exe + ext);
      std::error_code ec;
      if (fs::is_regular_file(cand, ec)) return cand.string();
    }
  }
#else
  for (auto& dir : split(env_or("PATH", ""), ':')) {
    if (dir.empty()) continue;
    fs::path cand = fs::path(dir) / exe;
    if (access(cand.string().c_str(), X_OK) == 0) return cand.string();
  }
#endif
  return "";
}

// ---------------------------------------------------------------------------
// 子进程实现
// ---------------------------------------------------------------------------

struct ChildProcess::Impl {
  std::function<void(const std::string&)> on_line;
  std::mutex line_mtx;
  std::mutex out_mtx;
  std::string output;
  bool started = false;
  bool exited = false;
  int code = -1;
  std::thread writer;
  std::thread r_out;
  std::thread r_err;

#ifdef _WIN32
  HANDLE h_process = nullptr;
  HANDLE h_in = nullptr;
  HANDLE h_out = nullptr;
  HANDLE h_err = nullptr;
#else
  pid_t pid = -1;
  int fd_in = -1;
  int fd_out = -1;
  int fd_err = -1;
#endif

  void emit_line(const std::string& line) {
    {
      std::lock_guard<std::mutex> lk(out_mtx);
      output += line;
      output += '\n';
    }
    std::function<void(const std::string&)> cb;
    {
      std::lock_guard<std::mutex> lk(line_mtx);
      cb = on_line;
    }
    if (cb) cb(line);
  }

  void join_threads() {
    if (writer.joinable()) writer.join();
    if (r_out.joinable()) r_out.join();
    if (r_err.joinable()) r_err.join();
  }
};

#ifdef _WIN32

static std::wstring utf8_to_wide(const std::string& s) {
  if (s.empty()) return L"";
  int len = MultiByteToWideChar(CP_UTF8, 0, s.data(),
                                static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0],
                      len);
  return out;
}

static std::wstring win_quote_arg(const std::wstring& a) {
  if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
  std::wstring out = L"\"";
  size_t bs = 0;
  for (wchar_t c : a) {
    if (c == L'\\') {
      ++bs;
    } else if (c == L'"') {
      out.append(bs * 2 + 1, L'\\');
      out += L'"';
      bs = 0;
    } else {
      if (bs) {
        out.append(bs, L'\\');
        bs = 0;
      }
      out += c;
    }
  }
  if (bs) out.append(bs * 2, L'\\');
  out += L'"';
  return out;
}

static bool win_read_loop(ChildProcess::Impl* impl, HANDLE h) {
  std::string partial;
  char buf[4096];
  for (;;) {
    DWORD got = 0;
    if (!ReadFile(h, buf, sizeof(buf), &got, nullptr) || got == 0) break;
    partial.append(buf, got);
    for (;;) {
      size_t nl = partial.find('\n');
      if (nl == std::string::npos) break;
      std::string line = partial.substr(0, nl);
      partial.erase(0, nl + 1);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      impl->emit_line(line);
    }
  }
  if (!partial.empty()) {
    if (partial.back() == '\r') partial.pop_back();
    impl->emit_line(partial);
  }
  return true;
}

bool ChildProcess::start(const std::vector<std::string>& argv,
                         const std::string* stdin_data,
                         std::function<void(const std::string&)> on_line) {
  impl_.reset(new Impl());
  impl_->on_line = std::move(on_line);
  if (argv.empty()) return false;

  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  HANDLE in_r = nullptr, in_w = nullptr, out_r = nullptr, out_w = nullptr,
         err_r = nullptr, err_w = nullptr;
  if (!CreatePipe(&in_r, &in_w, &sa, 0)) return false;
  if (!CreatePipe(&out_r, &out_w, &sa, 0)) return false;
  if (!CreatePipe(&err_r, &err_w, &sa, 0)) return false;
  SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

  std::wstring cmdline;
  for (size_t i = 0; i < argv.size(); ++i) {
    if (i) cmdline += L' ';
    cmdline += win_quote_arg(utf8_to_wide(argv[i]));
  }

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdInput = in_r;
  si.hStdOutput = out_w;
  si.hStdError = err_w;

  PROCESS_INFORMATION pi{};
  std::vector<wchar_t> mutable_cmd(cmdline.begin(), cmdline.end());
  mutable_cmd.push_back(L'\0');
  BOOL ok = CreateProcessW(nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(in_r);
  CloseHandle(out_w);
  CloseHandle(err_w);
  if (!ok) {
    CloseHandle(in_w);
    CloseHandle(out_r);
    CloseHandle(err_r);
    return false;
  }
  impl_->h_process = pi.hProcess;
  impl_->h_in = in_w;
  impl_->h_out = out_r;
  impl_->h_err = err_r;
  impl_->started = true;
  CloseHandle(pi.hThread);

  Impl* impl = impl_.get();
  impl->r_out = std::thread([impl] {
    win_read_loop(impl, impl->h_out);
  });
  impl->r_err = std::thread([impl] {
    win_read_loop(impl, impl->h_err);
  });
  impl->writer = std::thread([impl, stdin_data] {
    if (stdin_data && !stdin_data->empty()) {
      size_t off = 0;
      while (off < stdin_data->size()) {
        DWORD chunk = static_cast<DWORD>(
            std::min<size_t>(stdin_data->size() - off, 65536));
        DWORD written = 0;
        if (!WriteFile(impl->h_in, stdin_data->data() + off, chunk, &written,
                       nullptr) ||
            written == 0)
          break;
        off += written;
      }
    }
    if (impl->h_in) {
      CloseHandle(impl->h_in);
      impl->h_in = nullptr;
    }
  });
  return true;
}

bool ChildProcess::wait_for(int timeout_ms) {
  if (!impl_ || !impl_->started) return false;
  if (impl_->exited) return true;
  DWORD wait = timeout_ms < 0 ? INFINITE : static_cast<DWORD>(timeout_ms);
  DWORD r = WaitForSingleObject(impl_->h_process, wait);
  if (r != WAIT_OBJECT_0) return false;
  impl_->join_threads();
  DWORD code = 0;
  GetExitCodeProcess(impl_->h_process, &code);
  impl_->code = static_cast<int>(code);
  impl_->exited = true;
  CloseHandle(impl_->h_process);
  impl_->h_process = nullptr;
  CloseHandle(impl_->h_out);
  CloseHandle(impl_->h_err);
  impl_->h_out = nullptr;
  impl_->h_err = nullptr;
  if (impl_->h_in) {
    CloseHandle(impl_->h_in);
    impl_->h_in = nullptr;
  }
  return true;
}

int ChildProcess::wait() {
  if (!impl_ || !impl_->started) return -1;
  wait_for(-1);
  return impl_->code;
}

void ChildProcess::kill() {
  if (!impl_ || !impl_->started || impl_->exited) return;
  TerminateProcess(impl_->h_process, 1);
}

#else  // POSIX

static void posix_read_loop(ChildProcess::Impl* impl, int fd) {
  std::string partial;
  char buf[4096];
  for (;;) {
    ssize_t n = read(fd, buf, sizeof(buf));
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      break;
    }
    partial.append(buf, static_cast<size_t>(n));
    for (;;) {
      size_t nl = partial.find('\n');
      if (nl == std::string::npos) break;
      std::string line = partial.substr(0, nl);
      partial.erase(0, nl + 1);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      impl->emit_line(line);
    }
  }
  if (!partial.empty()) {
    if (partial.back() == '\r') partial.pop_back();
    impl->emit_line(partial);
  }
}

bool ChildProcess::start(const std::vector<std::string>& argv,
                         const std::string* stdin_data,
                         std::function<void(const std::string&)> on_line) {
  impl_.reset(new Impl());
  impl_->on_line = std::move(on_line);
  if (argv.empty()) return false;

  int in_pipe[2], out_pipe[2], err_pipe[2];
  if (pipe(in_pipe) != 0) return false;
  if (pipe(out_pipe) != 0) {
    close(in_pipe[0]);
    close(in_pipe[1]);
    return false;
  }
  if (pipe(err_pipe) != 0) {
    close(in_pipe[0]);
    close(in_pipe[1]);
    close(out_pipe[0]);
    close(out_pipe[1]);
    return false;
  }

  std::vector<char*> cargv;
  for (auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
  cargv.push_back(nullptr);

  pid_t pid = fork();
  if (pid < 0) {
    close(in_pipe[0]);
    close(in_pipe[1]);
    close(out_pipe[0]);
    close(out_pipe[1]);
    close(err_pipe[0]);
    close(err_pipe[1]);
    return false;
  }
  if (pid == 0) {
    dup2(in_pipe[0], STDIN_FILENO);
    dup2(out_pipe[1], STDOUT_FILENO);
    dup2(err_pipe[1], STDERR_FILENO);
    close(in_pipe[0]);
    close(in_pipe[1]);
    close(out_pipe[0]);
    close(out_pipe[1]);
    close(err_pipe[0]);
    close(err_pipe[1]);
    execvp(cargv[0], cargv.data());
    _exit(127);
  }
  close(in_pipe[0]);
  close(out_pipe[1]);
  close(err_pipe[1]);
  impl_->pid = pid;
  impl_->fd_in = in_pipe[1];
  impl_->fd_out = out_pipe[0];
  impl_->fd_err = err_pipe[0];
  impl_->started = true;

  Impl* impl = impl_.get();
  impl->r_out = std::thread([impl] { posix_read_loop(impl, impl->fd_out); });
  impl->r_err = std::thread([impl] { posix_read_loop(impl, impl->fd_err); });
  impl->writer = std::thread([impl, stdin_data] {
    if (stdin_data && !stdin_data->empty()) {
      size_t off = 0;
      while (off < stdin_data->size()) {
        ssize_t w = write(impl->fd_in, stdin_data->data() + off,
                          stdin_data->size() - off);
        if (w <= 0) {
          if (w < 0 && errno == EINTR) continue;
          break;
        }
        off += static_cast<size_t>(w);
      }
    }
    if (impl->fd_in >= 0) {
      close(impl->fd_in);
      impl->fd_in = -1;
    }
  });
  return true;
}

bool ChildProcess::wait_for(int timeout_ms) {
  if (!impl_ || !impl_->started) return false;
  if (impl_->exited) return true;
  uint64_t deadline = timeout_ms > 0 ? now_ms() + static_cast<uint64_t>(timeout_ms)
                                     : 0;
  for (;;) {
    int status = 0;
    pid_t r = waitpid(impl_->pid, &status, WNOHANG);
    if (r == impl_->pid) {
      impl_->join_threads();
      if (WIFEXITED(status))
        impl_->code = WEXITSTATUS(status);
      else if (WIFSIGNALED(status))
        impl_->code = 128 + WTERMSIG(status);
      else
        impl_->code = -1;
      impl_->exited = true;
      close(impl_->fd_out);
      close(impl_->fd_err);
      impl_->fd_out = impl_->fd_err = -1;
      return true;
    }
    if (r < 0) {
      impl_->join_threads();
      impl_->code = -1;
      impl_->exited = true;
      return true;
    }
    if (timeout_ms == 0) return false;
    if (timeout_ms > 0 && now_ms() >= deadline) return false;
    sleep_ms(5);
  }
}

int ChildProcess::wait() {
  if (!impl_ || !impl_->started) return -1;
  wait_for(-1);
  return impl_->code;
}

void ChildProcess::kill() {
  if (!impl_ || !impl_->started || impl_->exited) return;
  ::kill(impl_->pid, SIGKILL);
}

#endif

ChildProcess::ChildProcess() = default;

ChildProcess::~ChildProcess() {
  if (impl_ && impl_->started) {
    if (!impl_->exited) {
      kill();
      wait();
    }
  }
}

bool ChildProcess::running() {
  if (!impl_ || !impl_->started || impl_->exited) return false;
  return !wait_for(0);
}

int ChildProcess::exit_code() { return impl_ ? impl_->code : -1; }

ProcessResult run_process(const std::vector<std::string>& argv,
                          const std::string* stdin_data,
                          std::function<void(const std::string&)> on_line,
                          int timeout_ms) {
  ProcessResult res;
  ChildProcess p;
  auto collector = [&](const std::string& line) {
    res.output += line;
    res.output += '\n';
    if (on_line) on_line(line);
  };
  if (!p.start(argv, stdin_data, collector)) return res;
  res.started = true;
  bool done = p.wait_for(timeout_ms < 0 ? -1 : timeout_ms);
  if (!done) {
    res.timed_out = true;
    p.kill();
    p.wait();
  }
  res.exit_code = p.exit_code();
  return res;
}

}  // namespace mahe
