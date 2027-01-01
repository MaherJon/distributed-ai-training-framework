#include "logger.hpp"

#include <iostream>
#include <mutex>

#include "util.hpp"

namespace mahe {

namespace {
std::mutex g_sink_mtx;
LogSink g_sink;

void default_sink(const std::string& line) {
  std::cerr << line << '\n';
  std::cerr.flush();
}
}  // namespace

void set_log_sink(LogSink sink) {
  std::lock_guard<std::mutex> lk(g_sink_mtx);
  g_sink = std::move(sink);
}

void log_emit(const std::string& level, const std::string& name,
              const std::string& msg) {
  std::string line = hms_now() + " " + level + " " + name + ": " + msg;
  LogSink sink;
  {
    std::lock_guard<std::mutex> lk(g_sink_mtx);
    sink = g_sink;
  }
  if (sink)
    sink(line);
  else
    default_sink(line);
}

void Logger::debug(const std::string& msg) const { log_emit("DEBUG", name_, msg); }
void Logger::info(const std::string& msg) const { log_emit("INFO", name_, msg); }
void Logger::warn(const std::string& msg) const { log_emit("WARN", name_, msg); }
void Logger::error(const std::string& msg) const { log_emit("ERROR", name_, msg); }

}  // namespace mahe
