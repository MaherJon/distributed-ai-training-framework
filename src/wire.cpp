#include "wire.hpp"

#include <cstdint>
#include <cstring>
#include <stdexcept>

#include "mahe/protocol.hpp"

namespace mahe {

std::string wire_pack(const Json& meta, const std::string& blob) {
  std::string head = meta.dump();
  std::string out;
  out.reserve(8 + head.size() + blob.size());
  write_u32le(out, static_cast<uint32_t>(head.size()));
  write_u32le(out, static_cast<uint32_t>(blob.size()));
  out += head;
  out += blob;
  return out;
}

WireUnpacked wire_unpack(const std::string& payload) {
  if (payload.size() < 8) throw std::runtime_error("payload too short");
  uint32_t json_len = read_u32le(payload.data());
  uint32_t blob_len = read_u32le(payload.data() + 4);
  size_t json_end = 8 + static_cast<size_t>(json_len);
  if (json_end > payload.size())
    throw std::runtime_error("payload json truncated");
  WireUnpacked out;
  std::string err;
  if (!Json::parse(payload.substr(8, json_len), out.meta, &err))
    throw std::runtime_error("payload json invalid: " + err);
  size_t blob_end =
      std::min(payload.size(), json_end + static_cast<size_t>(blob_len));
  out.blob = payload.substr(json_end, blob_end - json_end);
  return out;
}

std::string vec_to_blob(const std::vector<float>& v) {
  std::string out(v.size() * sizeof(float), '\0');
  if (!v.empty()) std::memcpy(&out[0], v.data(), out.size());
  return out;
}

std::vector<float> blob_to_vec(const std::string& blob) {
  size_t n = blob.size() / 4;
  std::vector<float> out(n);
  if (n > 0) std::memcpy(out.data(), blob.data(), n * sizeof(float));
  return out;
}

}  // namespace mahe
