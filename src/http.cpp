#include "http.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "mahe/transport.hpp"
#include "util.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace mahe {

namespace {

struct ParsedUrl {
  std::string scheme;
  std::string host;
  int port = 80;
  std::string path;
  bool valid = false;
};

ParsedUrl parse_url(const std::string& url) {
  ParsedUrl u;
  size_t pos = url.find("://");
  if (pos == std::string::npos) return u;
  u.scheme = to_lower(url.substr(0, pos));
  std::string rest = url.substr(pos + 3);
  size_t slash = rest.find('/');
  std::string hostport = slash == std::string::npos ? rest : rest.substr(0, slash);
  u.path = slash == std::string::npos ? "/" : rest.substr(slash);
  size_t colon = hostport.rfind(':');
  if (colon != std::string::npos && hostport.find(']') == std::string::npos) {
    u.host = hostport.substr(0, colon);
    u.port = std::atoi(hostport.substr(colon + 1).c_str());
  } else {
    u.host = hostport;
  }
  if (u.port == 0) u.port = u.scheme == "https" ? 443 : 80;
  u.valid = !u.host.empty() && (u.scheme == "http" || u.scheme == "https");
  return u;
}

std::string decode_chunked(const std::string& in) {
  std::string out;
  size_t pos = 0;
  for (;;) {
    size_t eol = in.find("\r\n", pos);
    if (eol == std::string::npos) break;
    std::string size_str = in.substr(pos, eol - pos);
    size_t semi = size_str.find(';');
    if (semi != std::string::npos) size_str = size_str.substr(0, semi);
    size_t size = std::strtoul(size_str.c_str(), nullptr, 16);
    pos = eol + 2;
    if (size == 0) break;
    if (pos + size > in.size()) size = in.size() - pos;
    out.append(in, pos, size);
    pos += size;
    if (in.compare(pos, 2, "\r\n") == 0) pos += 2;
  }
  return out;
}

HttpResponse http_plain(const ParsedUrl& u, const std::string& method,
                        const std::vector<std::pair<std::string, std::string>>& headers,
                        const std::string& body, int timeout_ms) {
  HttpResponse res;
  sock::startup();
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* info = nullptr;
  std::string port_str = std::to_string(u.port);
  if (getaddrinfo(u.host.c_str(), port_str.c_str(), &hints, &info) != 0 || !info) {
    res.error = "DNS 解析失败：" + u.host;
    return res;
  }
#ifdef _WIN32
  SOCKET fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd == INVALID_SOCKET) {
    freeaddrinfo(info);
    res.error = "socket 创建失败";
    return res;
  }
  DWORD tv = static_cast<DWORD>(timeout_ms > 0 ? timeout_ms : 10000);
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
  int cr = ::connect(fd, info->ai_addr, static_cast<int>(info->ai_addrlen));
  freeaddrinfo(info);
  if (cr != 0) {
    closesocket(fd);
    res.error = "连接失败：" + u.host + ":" + port_str;
    return res;
  }
#else
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    freeaddrinfo(info);
    res.error = "socket 创建失败";
    return res;
  }
  timeval tv{};
  tv.tv_sec = (timeout_ms > 0 ? timeout_ms : 10000) / 1000;
  tv.tv_usec = ((timeout_ms > 0 ? timeout_ms : 10000) % 1000) * 1000;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  int cr = ::connect(fd, info->ai_addr, info->ai_addrlen);
  freeaddrinfo(info);
  if (cr != 0) {
    ::close(fd);
    res.error = "连接失败：" + u.host + ":" + port_str;
    return res;
  }
#endif

  std::string req = method + " " + u.path + " HTTP/1.1\r\n";
  req += "Host: " + u.host + (u.port == 80 ? "" : ":" + port_str) + "\r\n";
  req += "User-Agent: mahe/0.2\r\n";
  req += "Accept: */*\r\n";
  req += "Connection: close\r\n";
  for (const auto& h : headers) req += h.first + ": " + h.second + "\r\n";
  req += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
  req += body;

  size_t sent = 0;
  while (sent < req.size()) {
#ifdef _WIN32
    int n = ::send(fd, req.data() + sent, static_cast<int>(req.size() - sent), 0);
#else
    ssize_t n = ::send(fd, req.data() + sent, req.size() - sent, 0);
#endif
    if (n <= 0) break;
    sent += static_cast<size_t>(n);
  }

  std::string raw;
  char buf[4096];
  for (;;) {
#ifdef _WIN32
    int n = ::recv(fd, buf, sizeof(buf), 0);
#else
    ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
#endif
    if (n <= 0) break;
    raw.append(buf, static_cast<size_t>(n));
  }
#ifdef _WIN32
  closesocket(fd);
#else
  ::close(fd);
#endif

  size_t hdr_end = raw.find("\r\n\r\n");
  if (hdr_end == std::string::npos) {
    res.error = "HTTP 响应不完整";
    return res;
  }
  std::string head = raw.substr(0, hdr_end);
  std::string body_raw = raw.substr(hdr_end + 4);
  auto head_lines = split(head, '\n');
  if (head_lines.empty()) {
    res.error = "HTTP 响应为空";
    return res;
  }
  std::string status_line = trim(head_lines[0]);
  size_t sp = status_line.find(' ');
  if (sp == std::string::npos) {
    res.error = "HTTP 状态行无效";
    return res;
  }
  res.status = std::atoi(status_line.c_str() + sp + 1);
  bool chunked = false;
  long long content_len = -1;
  for (size_t i = 1; i < head_lines.size(); ++i) {
    std::string line = trim(head_lines[i]);
    std::string low = to_lower(line);
    if (starts_with(low, "transfer-encoding:") &&
        low.find("chunked") != std::string::npos)
      chunked = true;
    if (starts_with(low, "content-length:")) {
      std::string v = trim(line.substr(line.find(':') + 1));
      content_len = std::atoll(v.c_str());
    }
  }
  if (chunked) {
    res.body = decode_chunked(body_raw);
  } else if (content_len >= 0 &&
             static_cast<size_t>(content_len) <= body_raw.size()) {
    res.body = body_raw.substr(0, static_cast<size_t>(content_len));
  } else {
    res.body = body_raw;
  }
  res.ok = true;
  return res;
}

HttpResponse http_via_curl(
    const std::string& method, const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& body, int timeout_ms) {
  HttpResponse res;
  std::string curl = find_in_path("curl");
  if (curl.empty()) {
    res.error = "未找到 curl，无法访问 HTTPS";
    return res;
  }
  int secs = std::max(1, timeout_ms / 1000);
  std::vector<std::string> args = {curl, "-sS", "-m", std::to_string(secs), "-X",
                                   method, "-w", "\n%{http_code}"};
  for (const auto& h : headers) {
    args.push_back("-H");
    args.push_back(h.first + ": " + h.second);
  }
  if (!body.empty() || method == "POST" || method == "PUT") {
    args.push_back("--data-binary");
    args.push_back("@-");
  }
  args.push_back(url);
  ProcessResult r =
      run_process(args, &body, nullptr, timeout_ms > 0 ? timeout_ms + 2000 : -1);
  if (!r.started) {
    res.error = "无法启动 curl";
    return res;
  }
  if (r.exit_code != 0) {
    res.error = "curl 请求失败（exit=" + std::to_string(r.exit_code) + "）" +
                (r.output.empty() ? "" : "：" + trim(r.output));
    return res;
  }
  std::string out = r.output;
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
  size_t nl = out.rfind('\n');
  std::string code_str = nl == std::string::npos ? out : out.substr(nl + 1);
  std::string resp_body = nl == std::string::npos ? "" : out.substr(0, nl);
  if (!resp_body.empty() && resp_body.back() == '\r') resp_body.pop_back();
  res.status = std::atoi(code_str.c_str());
  res.body = resp_body;
  res.ok = true;
  return res;
}

}  // namespace

HttpResponse http_request(
    const std::string& method, const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& body, int timeout_ms) {
  ParsedUrl u = parse_url(url);
  if (!u.valid) {
    HttpResponse res;
    res.error = "无效 URL：" + url;
    return res;
  }
  if (u.scheme == "https") return http_via_curl(method, url, headers, body, timeout_ms);
  return http_plain(u, method, headers, body, timeout_ms);
}

}  // namespace mahe
