// 极简 HTTP 客户端：http:// 走内置 socket 实现；https:// 调用系统 curl（可选）。
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace mahe {

struct HttpResponse {
  bool ok = false;
  int status = 0;
  std::string body;
  std::string error;
};

HttpResponse http_request(
    const std::string& method, const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& body, int timeout_ms);

}  // namespace mahe
