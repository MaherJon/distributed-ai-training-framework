// 局域网设备发现：识别可部署子端（电脑 / NAS / 已运行 MAHE 的主机）。
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "json.hpp"

namespace mahe {

inline constexpr int SSH_PORT = 22;
inline constexpr int SMB_PORT = 445;
inline constexpr int NETBIOS_PORT = 139;
inline constexpr int RDP_PORT = 3389;
inline constexpr int WINRM_PORT = 5985;
inline constexpr int AFP_PORT = 548;
inline constexpr int VNC_PORT = 5900;
inline constexpr int PRINT_PORT = 9100;
inline constexpr int MAHE_PORT = 47820;
inline constexpr int MAX_SCAN_HOSTS = 1024;

struct Device {
  std::string ip;
  std::string name;
  std::string hostname;
  std::string netbios;
  std::string mac;
  std::string vendor;
  std::string os;
  std::string type;
  std::string kind;
  std::vector<int> ports;
  std::string channel;
  bool deployable = false;
  bool mahe = false;
  bool candidate = false;
  std::string note;
  std::string reason;
  double latency_ms = 0.0;
  std::string scanned_at;

  Json to_json() const;
};

struct DescribeOptions {
  double latency_ms = 0.0;
  std::string hostname;
  std::string netbios;
  std::string mac;
  std::vector<int> ports;
};

struct DeployChannelInfo {
  std::string channel;
  bool deployable = false;
  std::string note;
};

std::string normalize_mac(const std::string& raw);
std::string mac_vendor(const std::string& mac);
std::pair<std::string, std::string> classify_os(const std::vector<int>& ports);
std::pair<std::string, std::string> kind_of(const std::string& vendor,
                                            const std::string& hostname,
                                            const std::string& netbios,
                                            const std::vector<int>& ports);
DeployChannelInfo deploy_channel(const std::string& kind,
                                 const std::vector<int>& ports);
bool is_candidate(const std::string& kind, const std::string& channel,
                  bool deployable, bool mahe);
Device describe_device(const std::string& ip, const DescribeOptions& opts);

bool is_valid_ipv4(const std::string& ip);
uint32_t ip_to_int(const std::string& ip);
std::string int_to_ip(uint32_t n);
bool is_private_ip(const std::string& ip);

struct Cidr {
  std::string spec;
  int bits = 32;
  uint32_t network = 0;
  uint32_t broadcast = 0;
  uint64_t size = 1;
};
Cidr parse_cidr(const std::string& spec);  // 无效抛 std::runtime_error
std::vector<std::string> network_hosts(const Cidr& net);
std::vector<std::string> local_ipv4_addresses();

bool tcp_probe(const std::string& ip, int port, int timeout_ms);
bool tcp_alive(const std::string& ip, const std::vector<int>& ports,
               int timeout_ms);
std::pair<bool, double> ping_host(const std::string& ip, int timeout_ms);
std::vector<int> probe_ports(const std::string& ip, const std::vector<int>& ports,
                             int timeout_ms);
std::string resolve_name(const std::string& ip);
std::string netbios_name(const std::string& ip);
std::string read_arp_table_lookup(const std::string& ip);

struct ScanOptions {
  std::string subnet;
  int prefix = 24;
  std::function<void(const Device&)> on_device;
  std::function<void(const std::string& kind, const std::string& text)> on_log;
};

std::vector<Device> scan_devices(const ScanOptions& opts);

}  // namespace mahe
