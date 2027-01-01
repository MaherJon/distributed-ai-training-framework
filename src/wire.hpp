// 任务/梯度负载的二级封装：8B 头(json_len, blob_len) + json + 原始字节。
#pragma once

#include <string>
#include <vector>

#include "json.hpp"

namespace mahe {

std::string wire_pack(const Json& meta, const std::string& blob = "");
struct WireUnpacked {
  Json meta;
  std::string blob;
};
WireUnpacked wire_unpack(const std::string& payload);

std::string vec_to_blob(const std::vector<float>& v);
std::vector<float> blob_to_vec(const std::string& blob);

}  // namespace mahe
