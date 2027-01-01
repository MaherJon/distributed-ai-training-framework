#include "community.hpp"

#include <set>
#include <stdexcept>

#include "http.hpp"
#include "logger.hpp"
#include "util.hpp"

namespace mahe {

namespace {
Logger g_log("mahe.community");
}

std::string community_url() {
  std::string v = trim(env_or("MAHE_COMMUNITY_URL", ""));
  while (!v.empty() && v.back() == '/') v.pop_back();
  return v;
}

bool validate_community_spec(const Json& raw, DatasetSpec& out) {
  if (!raw.is_object()) return false;
  DatasetSpec spec;
  try {
    spec = normalize_spec(raw);
  } catch (const std::exception&) {
    return false;
  }
  spec.source = "community";
  if (!starts_with(spec.id, "community:")) {
    std::string raw_id = raw.has("id") ? raw.get("id").as_string("") : "";
    std::string raw_name = raw.has("name") ? raw.get("name").as_string("") : "";
    spec.id = "community:" + (!raw_id.empty() ? raw_id : raw_name);
    spec.name = !raw_name.empty() ? raw_name : spec.id;
  }
  if (raw.has("author")) spec.author = raw.get("author").as_string("");
  out = spec;
  return true;
}

std::vector<DatasetSpec> fetch_catalog(const std::string& url, int timeout_ms) {
  std::string base = url;
  while (!base.empty() && base.back() == '/') base.pop_back();
  if (base.empty()) return {};
  std::string target =
      ends_with(base, ".json") ? base : base + "/catalog.json";

  HttpResponse resp = http_request("GET", target, {}, "", timeout_ms);
  if (!resp.ok || resp.status != 200) {
    g_log.info("社区目录不可用（" + target + "）：" +
               (resp.ok ? "HTTP " + std::to_string(resp.status) : resp.error));
    return {};
  }
  Json payload;
  std::string err;
  if (!Json::parse(resp.body, payload, &err)) {
    g_log.info("社区目录不可用（" + target + "）：JSON 解析失败 " + err);
    return {};
  }
  const std::vector<Json>* items = nullptr;
  if (payload.is_array()) {
    items = &payload.arr;
  } else if (payload.is_object() && payload.get("datasets").is_array()) {
    items = &payload.get("datasets").arr;
  }
  if (!items) return {};
  std::vector<DatasetSpec> out;
  for (const auto& raw : *items) {
    DatasetSpec spec;
    if (validate_community_spec(raw, spec)) out.push_back(spec);
  }
  return out;
}

CatalogInfo catalog_info(const std::string& base_in) {
  std::string base = base_in;
  while (!base.empty() && base.back() == '/') base.pop_back();
  CatalogInfo info;
  info.datasets = list_builtin();
  std::set<std::string> seen;
  for (const auto& d : info.datasets) seen.insert(d.id);
  info.configured = !base.empty();
  info.url = base;
  if (!base.empty()) {
    auto remote = fetch_catalog(base);
    info.count = static_cast<int>(remote.size());
    for (const auto& spec : remote) {
      if (!seen.count(spec.id)) {
        info.datasets.push_back(spec);
        seen.insert(spec.id);
      }
    }
  }
  return info;
}

}  // namespace mahe
