// 社区数据集目录（可配置数据源）：从 <base>/catalog.json 拉取并合并到内置列表。
#pragma once

#include <string>
#include <vector>

#include "data.hpp"
#include "json.hpp"

namespace mahe {

inline constexpr int CATALOG_TIMEOUT_MS = 4000;

std::string community_url();
bool validate_community_spec(const Json& raw, DatasetSpec& out);
std::vector<DatasetSpec> fetch_catalog(const std::string& url,
                                       int timeout_ms = CATALOG_TIMEOUT_MS);

struct CatalogInfo {
  std::vector<DatasetSpec> datasets;
  bool configured = false;
  std::string url;
  int count = 0;
};

// base 为空串表示未配置社区地址（仅返回内置数据集）
CatalogInfo catalog_info(const std::string& base);

}  // namespace mahe
