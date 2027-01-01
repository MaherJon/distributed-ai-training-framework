#include "agent.hpp"

#include "http.hpp"
#include "json.hpp"
#include "util.hpp"

namespace mahe {

namespace {

const char* kSystemPrompt =
    "你是分布式 AI 训练框架 MAHE 的中文助手。用户多为新手，请用简短、可执行的"
    "中文回答：先给结论，再给 1-3 步操作。不要编造 MAHE 没有的功能。"
    "你了解的概念：轮数(rounds)=参数聚合次数；每轮步数(k_steps)=每个节点"
    "本地训练的 mini-batch 数；等效轮数(epoch)=全局处理样本数/数据集大小，"
    "1~50 为正常区间。模型默认保存为 .npz 文件。";

std::string api_key() { return trim(env_or(DEEPSEEK_KEY_ENV, "")); }

std::string strip_slashes(std::string s) {
  while (!s.empty() && s.back() == '/') s.pop_back();
  return s;
}

}  // namespace

AgentStatus agent_status() {
  AgentStatus st;
  std::string key = api_key();
  st.enabled = !key.empty();
  st.model = env_or("MAHE_DEEPSEEK_MODEL", DEEPSEEK_DEFAULT_MODEL);
  st.base_url = strip_slashes(env_or("MAHE_DEEPSEEK_BASE", DEEPSEEK_DEFAULT_BASE));
  st.hint = st.enabled
                ? "已配置密钥，可直接对话"
                : std::string("设置环境变量 ") + DEEPSEEK_KEY_ENV +
                      " 并重启引擎后启用";
  return st;
}

std::string agent_ask(const std::string& text,
                      const std::vector<ChatMessage>& history) {
  std::string key = api_key();
  if (key.empty())
    throw AgentUnavailable(std::string("未配置 ") + DEEPSEEK_KEY_ENV +
                           "，智能助手暂不可用");
  std::string question = trim(text);
  if (question.empty()) throw AgentUnavailable("请输入问题");

  Json messages = Json::array();
  auto add_msg = [&](const std::string& role, const std::string& content) {
    Json m = Json::object();
    m.set("role", Json::string(role));
    m.set("content", Json::string(content));
    messages.push(std::move(m));
  };
  add_msg("system", kSystemPrompt);
  size_t start = history.size() > 8 ? history.size() - 8 : 0;
  for (size_t i = start; i < history.size(); ++i) {
    const auto& item = history[i];
    std::string content = trim(item.content);
    if ((item.role == "user" || item.role == "assistant") && !content.empty())
      add_msg(item.role, content);
  }
  add_msg("user", question);

  std::string base = strip_slashes(env_or("MAHE_DEEPSEEK_BASE", DEEPSEEK_DEFAULT_BASE));
  std::string model = env_or("MAHE_DEEPSEEK_MODEL", DEEPSEEK_DEFAULT_MODEL);

  Json payload = Json::object();
  payload.set("model", Json::string(model));
  payload.set("messages", messages);
  payload.set("temperature", Json::number(0.3));
  payload.set("stream", Json::boolean(false));

  std::vector<std::pair<std::string, std::string>> headers = {
      {"Content-Type", "application/json"},
      {"Authorization", "Bearer " + key},
  };
  HttpResponse resp = http_request("POST", base + "/chat/completions", headers,
                                   payload.dump(), 60000);
  if (!resp.ok)
    throw AgentUnavailable("请求失败：" + resp.error);
  if (resp.status < 200 || resp.status >= 300) {
    std::string detail = resp.body.substr(0, 300);
    throw AgentUnavailable("服务返回 " + std::to_string(resp.status) + "：" +
                           detail);
  }
  Json parsed;
  std::string err;
  if (!Json::parse(resp.body, parsed, &err))
    throw AgentUnavailable("响应格式异常：" + resp.body.substr(0, 200));
  try {
    const Json& choices = parsed.get("choices");
    if (!choices.is_array() || choices.arr.empty())
      throw std::runtime_error("no choices");
    const Json& content = choices.arr[0].get("message").get("content");
    if (!content.is_string()) throw std::runtime_error("no content");
    return trim(content.str);
  } catch (const std::exception&) {
    throw AgentUnavailable("响应格式异常：" + resp.body.substr(0, 200));
  }
}

}  // namespace mahe
