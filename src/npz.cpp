#include "npz.hpp"

#include <cstring>

#include "mahe/protocol.hpp"
#include "util.hpp"
#include "wire.hpp"

namespace mahe {

uint32_t crc32(const std::string& data) {
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t n = 0; n < 256; ++n) {
      uint32_t c = n;
      for (int k = 0; k < 8; ++k)
        c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
      table[n] = c;
    }
    init = true;
  }
  uint32_t crc = 0xffffffffu;
  for (unsigned char b : data)
    crc = table[(crc ^ b) & 0xffu] ^ (crc >> 8);
  return crc ^ 0xffffffffu;
}

static void write_u16(std::string& out, uint16_t v) {
  write_u16le(out, v);
}

std::string npy_buffer(const std::string& descr,
                       const std::vector<long long>& shape,
                       const std::string& data) {
  std::string shape_str;
  if (shape.empty()) {
    shape_str = "()";
  } else if (shape.size() == 1) {
    shape_str = "(" + std::to_string(shape[0]) + ",)";
  } else {
    shape_str = "(";
    for (size_t i = 0; i < shape.size(); ++i) {
      if (i) shape_str += ", ";
      shape_str += std::to_string(shape[i]);
    }
    shape_str += ")";
  }
  std::string header = "{'descr': '" + descr +
                       "', 'fortran_order': False, 'shape': " + shape_str +
                       ", }";
  const size_t prefix_len = 10;
  size_t total = prefix_len + header.size() + 1;
  size_t pad = (64 - (total % 64)) % 64;
  std::string header_str = header + std::string(pad, ' ') + "\n";
  std::string out;
  out.reserve(prefix_len + header_str.size() + data.size());
  out.append("\x93NUMPY", 6);
  out.push_back('\x01');
  out.push_back('\x00');
  write_u16(out, static_cast<uint16_t>(header_str.size()));
  out += header_str;
  out += data;
  return out;
}

namespace {

struct ZipEntry {
  std::string name;
  std::string data;
};

std::string zip_store(const std::vector<ZipEntry>& entries) {
  std::string chunks;
  std::string central;
  uint32_t offset = 0;
  const uint16_t dos_time = 0;
  const uint16_t dos_date = 0x0021;  // 1980-01-01
  for (const auto& e : entries) {
    uint32_t crc = crc32(e.data);
    uint32_t len = static_cast<uint32_t>(e.data.size());
    uint16_t name_len = static_cast<uint16_t>(e.name.size());

    std::string local;
    write_u32le(local, 0x04034b50u);
    write_u16(local, 20);
    write_u16(local, 0);
    write_u16(local, 0);
    write_u16(local, dos_time);
    write_u16(local, dos_date);
    write_u32le(local, crc);
    write_u32le(local, len);
    write_u32le(local, len);
    write_u16(local, name_len);
    write_u16(local, 0);
    local += e.name;
    chunks += local;
    chunks += e.data;

    std::string cd;
    write_u32le(cd, 0x02014b50u);
    write_u16(cd, 20);
    write_u16(cd, 20);
    write_u16(cd, 0);
    write_u16(cd, 0);
    write_u16(cd, dos_time);
    write_u16(cd, dos_date);
    write_u32le(cd, crc);
    write_u32le(cd, len);
    write_u32le(cd, len);
    write_u16(cd, name_len);
    write_u16(cd, 0);
    write_u16(cd, 0);
    write_u16(cd, 0);
    write_u16(cd, 0);
    write_u32le(cd, 0);
    write_u32le(cd, offset);
    cd += e.name;
    central += cd;
    offset += static_cast<uint32_t>(local.size() + e.data.size());
  }
  std::string end;
  write_u32le(end, 0x06054b50u);
  write_u16(end, 0);
  write_u16(end, 0);
  write_u16(end, static_cast<uint16_t>(entries.size()));
  write_u16(end, static_cast<uint16_t>(entries.size()));
  write_u32le(end, static_cast<uint32_t>(central.size()));
  write_u32le(end, offset);
  write_u16(end, 0);
  return chunks + central + end;
}

}  // namespace

std::string encode_checkpoint(const std::vector<float>& params, long long round) {
  std::string f32 = vec_to_blob(params);
  std::string i64;
  uint64_t r = static_cast<uint64_t>(round);
  for (int i = 0; i < 8; ++i)
    i64.push_back(static_cast<char>((r >> (8 * i)) & 0xFF));
  return zip_store({
      {"params.npy", npy_buffer("<f4", {static_cast<long long>(params.size())}, f32)},
      {"round.npy", npy_buffer("<i8", {}, i64)},
  });
}

bool save_checkpoint(const std::string& path, const std::vector<float>& params,
                     long long round) {
  std::string target = path_absolute(path);
  std::string dir = path_dirname(target);
  if (!dir.empty()) mkdirs(dir);
  return write_file(target, encode_checkpoint(params, round));
}

}  // namespace mahe
