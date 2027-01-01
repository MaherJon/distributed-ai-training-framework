// 日志：stderr 输出，支持自定义 sink（控制台界面重定向）。
#pragma once

#include <functional>
#include <string>

namespace mahe {

using LogSink = std::function<void(const std::string&)>;

void set_log_sink(LogSink sink);
void log_emit(const std::string& level, const std::string& name,
              const std::string& msg);

class Logger {
 public:
  explicit Logger(std::string name) : name_(std::move(name)) {}
  void debug(const std::string& msg) const;
  void info(const std::string& msg) const;
  void warn(const std::string& msg) const;
  void error(const std::string& msg) const;

 private:
  std::string name_;
};

}  // namespace mahe
