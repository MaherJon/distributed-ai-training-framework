// DeepSeek 智能助手接口：未配置密钥时不发起任何网络请求。
#pragma once

#include <stdexcept>
#include <string>
#include <vector>

namespace mahe {

inline constexpr const char* DEEPSEEK_DEFAULT_BASE = "https://api.deepseek.com";
inline constexpr const char* DEEPSEEK_DEFAULT_MODEL = "deepseek-chat";
inline constexpr const char* DEEPSEEK_KEY_ENV = "DEEPSEEK_API_KEY";

class AgentUnavailable : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct AgentStatus {
  bool enabled = false;
  std::string provider = "deepseek";
  std::string model;
  std::string base_url;
  std::string hint;
};

struct ChatMessage {
  std::string role;
  std::string content;
};

AgentStatus agent_status();
std::string agent_ask(const std::string& text,
                      const std::vector<ChatMessage>& history);

}  // namespace mahe
