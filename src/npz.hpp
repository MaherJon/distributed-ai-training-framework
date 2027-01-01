// .npz 检查点写出（ZIP store + NPY v1），与 NumPy 兼容。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mahe {

uint32_t crc32(const std::string& data);
std::string npy_buffer(const std::string& descr,
                       const std::vector<long long>& shape,
                       const std::string& data);
std::string encode_checkpoint(const std::vector<float>& params, long long round);
bool save_checkpoint(const std::string& path, const std::vector<float>& params,
                     long long round);

}  // namespace mahe
