#include "lan_scan.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <stdexcept>
#include <thread>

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
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace mahe {

namespace {

const std::vector<int>& probe_port_list() {
  static const std::vector<int> kPorts = {SSH_PORT,     SMB_PORT,  NETBIOS_PORT,
                                          RDP_PORT,     WINRM_PORT, AFP_PORT,
                                          VNC_PORT,     PRINT_PORT, MAHE_PORT};
  return kPorts;
}

bool has_port(const std::vector<int>& ports, int port) {
  for (int p : ports)
    if (p == port) return true;
  return false;
}

const std::map<std::string, std::string>& oui_table() {
  static const std::map<std::string, std::string> kOui = {
      // Apple
      {"000393", "Apple"}, {"000A27", "Apple"}, {"000D93", "Apple"},
      {"001B63", "Apple"}, {"001EC2", "Apple"}, {"002312", "Apple"},
      {"002500", "Apple"}, {"002608", "Apple"}, {"3C0754", "Apple"},
      {"6C709F", "Apple"}, {"8C8590", "Apple"}, {"ACBC32", "Apple"},
      {"B8E856", "Apple"}, {"D0E140", "Apple"}, {"F01898", "Apple"},
      {"F0DBE2", "Apple"}, {"78CA39", "Apple"}, {"7CD1C3", "Apple"},
      // Dell
      {"001422", "Dell"}, {"001C23", "Dell"}, {"00219B", "Dell"},
      {"180373", "Dell"}, {"24B6FD", "Dell"}, {"44A842", "Dell"},
      {"544E90", "Dell"}, {"782BCB", "Dell"}, {"B82A72", "Dell"},
      {"BC305B", "Dell"}, {"D4BED9", "Dell"}, {"149182", "Dell"},
      // HP
      {"001B78", "HP"}, {"00215A", "HP"}, {"0025B3", "HP"},
      {"3C4A92", "HP"}, {"3CD92B", "HP"}, {"40A8F0", "HP"},
      {"9457A5", "HP"}, {"A0481C", "HP"}, {"B05ADA", "HP"},
      {"D89D67", "HP"}, {"EC8EB5", "HP"}, {"9C8E99", "HP"},
      // Lenovo
      {"0012FE", "Lenovo"}, {"001E37", "Lenovo"}, {"28D244", "Lenovo"},
      {"309C23", "Lenovo"}, {"54EE75", "Lenovo"}, {"68F728", "Lenovo"},
      {"98FA9B", "Lenovo"}, {"C85B76", "Lenovo"}, {"6025B3", "Lenovo"},
      // Intel
      {"001B21", "Intel"}, {"001E64", "Intel"}, {"0024D7", "Intel"},
      {"3C970E", "Intel"}, {"448500", "Intel"}, {"7C7A91", "Intel"},
      {"8086F2", "Intel"}, {"B4D5BD", "Intel"},
      // ASUS
      {"001BFC", "ASUS"}, {"00248C", "ASUS"}, {"04D4C4", "ASUS"},
      {"1C872C", "ASUS"}, {"2C56DC", "ASUS"}, {"50465D", "ASUS"},
      {"704D7B", "ASUS"}, {"9C5C8E", "ASUS"}, {"AC220B", "ASUS"},
      {"D017C2", "ASUS"},
      // Gigabyte
      {"001A4D", "Gigabyte"}, {"1C1B0D", "Gigabyte"}, {"408D5C", "Gigabyte"},
      {"74D435", "Gigabyte"}, {"94DE80", "Gigabyte"}, {"B42E99", "Gigabyte"},
      // 虚拟机 / 容器
      {"000569", "VMware"}, {"000C29", "VMware"}, {"001C14", "VMware"},
      {"005056", "VMware"}, {"080027", "VirtualBox"}, {"00155D", "Hyper-V"},
      {"00163E", "Xen"}, {"525400", "QEMU"},
      // 单板机 / IoT
      {"B827EB", "Raspberry Pi"}, {"DCA632", "Raspberry Pi"},
      {"E45F01", "Raspberry Pi"}, {"2CCF67", "Raspberry Pi"},
      {"240AC4", "Espressif"}, {"2462AB", "Espressif"}, {"30AEA4", "Espressif"},
      {"5CCF7F", "Espressif"}, {"84CCA8", "Espressif"},
      // 网络设备
      {"001D0F", "TP-Link"}, {"14CC20", "TP-Link"}, {"50C7BF", "TP-Link"},
      {"A42BB0", "TP-Link"}, {"C025E9", "TP-Link"}, {"EC086B", "TP-Link"},
      {"F4F26D", "TP-Link"}, {"98DAC4", "TP-Link"},
      {"00146C", "Netgear"}, {"204E7F", "Netgear"}, {"A040A0", "Netgear"},
      {"9C3DCF", "Netgear"}, {"C40415", "Netgear"},
      {"001B11", "D-Link"}, {"1C7EE5", "D-Link"}, {"78321B", "D-Link"},
      {"0022B0", "D-Link"}, {"14D64D", "D-Link"},
      {"C83A35", "Tenda"}, {"D83214", "Tenda"}, {"0023CD", "Tenda"},
      {"000C42", "MikroTik"}, {"2CC81B", "MikroTik"}, {"488F5A", "MikroTik"},
      {"00156D", "Ubiquiti"}, {"245A4C", "Ubiquiti"}, {"788A20", "Ubiquiti"},
      {"F09FC2", "Ubiquiti"}, {"44D9E7", "Ubiquiti"}, {"802AA8", "Ubiquiti"},
      {"001AA1", "Cisco"}, {"001B54", "Cisco"}, {"2C3F38", "Cisco"},
      {"706BB9", "Cisco"}, {"00170F", "Cisco"}, {"002155", "Cisco"},
      {"000B86", "Aruba"}, {"6CF37F", "Aruba"}, {"94B40F", "Aruba"},
      {"001349", "Zyxel"}, {"5CF4AB", "Zyxel"}, {"002389", "H3C"},
      {"3CE5A6", "H3C"},
      // 手机 / 平板
      {"009EC8", "Xiaomi"}, {"286C07", "Xiaomi"}, {"34CE00", "Xiaomi"},
      {"508F4C", "Xiaomi"}, {"64B473", "Xiaomi"}, {"7811DC", "Xiaomi"},
      {"8CBEBE", "Xiaomi"}, {"F0B429", "Xiaomi"}, {"50EC50", "Xiaomi"},
      {"00E0FC", "Huawei"}, {"286ED4", "Huawei"}, {"4846FB", "Huawei"},
      {"5C7D5E", "Huawei"}, {"70723C", "Huawei"}, {"80B686", "Huawei"},
      {"9CB2B2", "Huawei"},
      {"0012FB", "Samsung"}, {"001599", "Samsung"}, {"001D25", "Samsung"},
      {"342387", "Samsung"}, {"5C0A5B", "Samsung"}, {"781FDB", "Samsung"},
      {"8C7712", "Samsung"}, {"A00798", "Samsung"}, {"C81479", "Samsung"},
      {"3C5AB4", "Google"}, {"546009", "Google"}, {"F4F5D8", "Google"},
      {"94EB2C", "Google"},
      // NAS / 打印机 / 电视盒子
      {"001132", "Synology"}, {"9009D0", "Synology"}, {"00089B", "QNAP"},
      {"245EBE", "QNAP"},
      {"000085", "Canon"}, {"001E8F", "Canon"}, {"2C9EFC", "Canon"},
      {"F48139", "Canon"}, {"88FB5B", "Canon"},
      {"000048", "Epson"}, {"080037", "Epson"}, {"64EB8C", "Epson"},
      {"A4EE57", "Epson"},
      {"008077", "Brother"}, {"30055C", "Brother"}, {"B42200", "Brother"},
      {"3C2AF4", "Brother"},
      {"0000AA", "Xerox"}, {"001BA9", "Xerox"},
      {"000074", "Ricoh"}, {"002673", "Ricoh"}, {"58B961", "Ricoh"},
      {"44650D", "Amazon"}, {"6837E9", "Amazon"}, {"74C246", "Amazon"},
      {"FC65DE", "Amazon"},
      {"000E58", "Sonos"}, {"5CAAFD", "Sonos"}, {"7828CA", "Sonos"},
  };
  return kOui;
}

bool in_set(const std::set<std::string>& s, const std::string& v) {
  return s.count(v) > 0;
}

const std::set<std::string>& network_vendors() {
  static const std::set<std::string> k = {"TP-Link", "Netgear", "D-Link",
                                          "Tenda",   "MikroTik", "Ubiquiti",
                                          "Cisco",   "Aruba",  "Zyxel",
                                          "H3C"};
  return k;
}
const std::set<std::string>& printer_vendors() {
  static const std::set<std::string> k = {"Canon", "Epson", "Brother",
                                          "Xerox", "Ricoh"};
  return k;
}
const std::set<std::string>& nas_vendors() {
  static const std::set<std::string> k = {"Synology", "QNAP"};
  return k;
}
const std::set<std::string>& phone_vendors() {
  static const std::set<std::string> k = {"Apple", "Samsung", "Xiaomi",
                                          "Huawei", "Google"};
  return k;
}
const std::set<std::string>& tv_vendors() {
  static const std::set<std::string> k = {"Amazon", "Roku", "LG", "Sony",
                                          "TCL", "Hisense"};
  return k;
}
const std::set<std::string>& iot_vendors() {
  static const std::set<std::string> k = {"Espressif", "Raspberry Pi",
                                          "Sonos"};
  return k;
}
const std::set<std::string>& pc_vendors() {
  static const std::set<std::string> k = {
      "Dell",  "HP",       "Lenovo",   "ASUS",  "Gigabyte", "Intel",
      "Apple", "Samsung",  "Microsoft", "Toshiba", "Fujitsu", "Acer",
      "VMware", "VirtualBox", "Hyper-V", "Xen", "QEMU"};
  return k;
}

const std::regex& router_name_re() {
  static const std::regex re(
      "(router|gateway|^gw[-_]?|accesspoint|^ap[-_]|switch|modem|firewall|openwrt|unifi|udm|mesh)",
      std::regex::icase);
  return re;
}
const std::regex& nas_name_re() {
  static const std::regex re("(nas|diskstation|synology|qnap|fileserver)",
                             std::regex::icase);
  return re;
}
const std::regex& printer_name_re() {
  static const std::regex re("(print|canon|epson|brother|xerox|ricoh|hp[-_]?[0-9a-f]{4})",
                             std::regex::icase);
  return re;
}

std::string regex_find_mac(const std::string& raw) {
  static const std::regex re("(?:[0-9a-fA-F]{1,2}[:-]){5}[0-9a-fA-F]{1,2}");
  std::smatch m;
  if (!std::regex_search(raw, m, re)) return "";
  return m.str(0);
}

int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::string regex_find_ipv4(const std::string& line) {
  static const std::regex re("(\\d{1,3}(?:\\.\\d{1,3}){3})");
  std::smatch m;
  if (!std::regex_search(line, m, re)) return "";
  return m.str(1);
}

std::string regex_find_netbios(const std::string& line) {
  static const std::regex re("^\\s*(\\S+)\\s+<00>\\s+UNIQUE",
                             std::regex::icase);
  std::smatch m;
  if (!std::regex_search(line, m, re)) return "";
  return trim(m.str(1));
}

}  // namespace

std::string normalize_mac(const std::string& raw) {
  std::string found = regex_find_mac(raw);
  if (found.empty()) return "";
  std::vector<std::string> parts;
  std::string cur;
  for (char c : found) {
    if (c == ':' || c == '-') {
      parts.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  parts.push_back(cur);
  if (parts.size() != 6) return "";
  int octets[6];
  bool all_zero = true, all_ff = true;
  for (int i = 0; i < 6; ++i) {
    if (parts[static_cast<size_t>(i)].empty() ||
        parts[static_cast<size_t>(i)].size() > 2)
      return "";
    int v = 0;
    for (char c : parts[static_cast<size_t>(i)]) {
      int h = hex_val(c);
      if (h < 0) return "";
      v = v * 16 + h;
    }
    octets[i] = v;
    if (v != 0) all_zero = false;
    if (v != 255) all_ff = false;
  }
  if (all_zero || all_ff) return "";
  if (octets[0] & 1) return "";
  std::string out;
  for (int i = 0; i < 6; ++i) {
    if (i) out.push_back(':');
    out += fmt("%02x", octets[i]);
  }
  return out;
}

std::string mac_vendor(const std::string& mac) {
  std::string norm = normalize_mac(mac);
  if (norm.empty()) return "";
  std::string key;
  for (char c : norm) {
    if (c == ':') continue;
    key.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
  }
  if (key.size() > 6) key.resize(6);
  auto it = oui_table().find(key);
  return it == oui_table().end() ? "" : it->second;
}

std::pair<std::string, std::string> classify_os(const std::vector<int>& ports) {
  if (has_port(ports, SMB_PORT) || has_port(ports, NETBIOS_PORT) ||
      has_port(ports, RDP_PORT) || has_port(ports, WINRM_PORT))
    return {"windows", "Windows 主机"};
  if (has_port(ports, AFP_PORT)) return {"macos", "macOS 主机"};
  if (has_port(ports, SSH_PORT)) return {"linux", "Linux / Unix 主机"};
  return {"unknown", "未知设备"};
}

std::pair<std::string, std::string> kind_of(const std::string& vendor,
                                            const std::string& hostname,
                                            const std::string& netbios,
                                            const std::vector<int>& ports) {
  std::string name = trim(hostname + " " + netbios);
  bool has_windows_mgmt = has_port(ports, SMB_PORT) ||
                          has_port(ports, NETBIOS_PORT) ||
                          has_port(ports, RDP_PORT) ||
                          has_port(ports, WINRM_PORT);
  bool has_mgmt = has_port(ports, SSH_PORT) || has_port(ports, AFP_PORT) ||
                  has_port(ports, VNC_PORT) || has_windows_mgmt;

  if (has_port(ports, PRINT_PORT)) return {"printer", "打印机"};
  if (in_set(printer_vendors(), vendor) && !has_windows_mgmt)
    return {"printer", "打印机"};
  if (std::regex_search(name, printer_name_re()) && !has_mgmt)
    return {"printer", "打印机"};

  if (in_set(network_vendors(), vendor) && !has_windows_mgmt)
    return {"router", "路由器 / AP"};
  if (std::regex_search(name, router_name_re()) && !has_mgmt)
    return {"router", "路由器 / AP"};

  if (in_set(nas_vendors(), vendor) || std::regex_search(name, nas_name_re()))
    return {"nas", "NAS / 存储"};

  if (!has_mgmt) {
    if (vendor == "Apple") return {"apple", "Apple 设备（Mac / iPhone）"};
    if (in_set(phone_vendors(), vendor)) return {"phone", "手机 / 平板"};
    if (in_set(tv_vendors(), vendor)) return {"tv", "电视 / 盒子"};
    if (in_set(iot_vendors(), vendor)) return {"iot", "IoT 设备"};
    if (in_set(pc_vendors(), vendor))
      return {"computer", "电脑（管理端口未开放）"};
    return {"unknown", "未知设备"};
  }

  auto os = classify_os(ports);
  return {"computer", os.second};
}

DeployChannelInfo deploy_channel(const std::string& kind,
                                 const std::vector<int>& ports) {
  if (kind != "computer" && kind != "nas" && kind != "unknown")
    return {"none", false, "非训练目标（手机 / 打印机 / 路由器等）"};
  if (has_port(ports, SSH_PORT))
    return {"ssh", true, "开放 SSH，可自动部署训练后端"};
  if (has_port(ports, WINRM_PORT))
    return {"winrm", false, "开放 WinRM，请使用手动部署脚本"};
  if (has_port(ports, SMB_PORT) || has_port(ports, NETBIOS_PORT) ||
      has_port(ports, RDP_PORT))
    return {"manual", false, "未开放 SSH，请使用手动部署脚本"};
  return {"manual", false, "未发现远程管理通道，请使用手动部署"};
}

bool is_candidate(const std::string& kind, const std::string& channel,
                  bool deployable, bool mahe) {
  if (mahe || deployable) return true;
  if (channel == "winrm") return true;
  return kind == "computer" || kind == "nas";
}

Device describe_device(const std::string& ip, const DescribeOptions& opts) {
  Device d;
  d.ip = ip;
  d.latency_ms = opts.latency_ms;
  d.hostname = opts.hostname;
  d.netbios = opts.netbios;
  std::vector<int> ports = opts.ports;
  std::sort(ports.begin(), ports.end());
  ports.erase(std::unique(ports.begin(), ports.end()), ports.end());
  d.ports = ports;
  d.mac = normalize_mac(opts.mac);
  d.vendor = mac_vendor(d.mac);
  auto k = kind_of(d.vendor, d.hostname, d.netbios, d.ports);
  d.kind = k.first;
  d.type = k.second;
  d.os = classify_os(d.ports).first;
  auto ch = deploy_channel(d.kind, d.ports);
  d.channel = ch.channel;
  d.deployable = ch.deployable;
  d.note = ch.note;
  d.mahe = has_port(d.ports, MAHE_PORT);
  d.candidate = is_candidate(d.kind, d.channel, d.deployable, d.mahe);

  d.name = !d.hostname.empty() ? d.hostname : d.netbios;
  if (d.name.empty() && !d.vendor.empty()) d.name = d.vendor + " 设备";
  if (d.name.empty()) d.name = "未命名设备";

  if (d.mahe) {
    d.note = "已运行 MAHE（端口 47820），可直接入网";
  } else if (d.kind != "computer" && d.kind != "nas" && d.kind != "unknown") {
    d.note = "非训练目标：" + d.type;
  }
  d.reason = d.candidate ? d.note : "无远程管理端口的非目标设备，默认隐藏";
  d.scanned_at = hms_now();
  return d;
}

Json Device::to_json() const {
  Json j = Json::object();
  j.set("ip", Json::string(ip));
  j.set("name", Json::string(name));
  j.set("hostname", Json::string(hostname));
  j.set("netbios", Json::string(netbios));
  j.set("mac", Json::string(mac));
  j.set("vendor", Json::string(vendor));
  j.set("os", Json::string(os));
  j.set("type", Json::string(type));
  j.set("kind", Json::string(kind));
  Json pa = Json::array();
  for (int p : ports) pa.push(Json::integer(p));
  j.set("ports", pa);
  j.set("channel", Json::string(channel));
  j.set("deployable", Json::boolean(deployable));
  j.set("mahe", Json::boolean(mahe));
  j.set("candidate", Json::boolean(candidate));
  j.set("note", Json::string(note));
  j.set("reason", Json::string(reason));
  j.set("latency_ms", Json::number(latency_ms));
  j.set("scanned_at", Json::string(scanned_at));
  return j;
}

// ---------------------------------------------------------------------------
// 网络基础
// ---------------------------------------------------------------------------

bool is_valid_ipv4(const std::string& ip) {
  auto parts = split(ip, '.');
  if (parts.size() != 4) return false;
  for (const auto& p : parts) {
    if (p.empty() || p.size() > 3) return false;
    for (char c : p)
      if (c < '0' || c > '9') return false;
    if (std::atoi(p.c_str()) > 255) return false;
  }
  return true;
}

uint32_t ip_to_int(const std::string& ip) {
  auto p = split(ip, '.');
  if (p.size() != 4) return 0;
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i)
    v = (v << 8) | static_cast<uint32_t>(std::atoi(p[static_cast<size_t>(i)].c_str()) & 0xFF);
  return v;
}

std::string int_to_ip(uint32_t n) {
  return fmt("%u.%u.%u.%u", (n >> 24) & 255, (n >> 16) & 255, (n >> 8) & 255,
             n & 255);
}

bool is_private_ip(const std::string& ip) {
  if (!is_valid_ipv4(ip)) return false;
  uint32_t n = ip_to_int(ip);
  uint32_t first = n >> 24;
  uint32_t second = (n >> 16) & 255;
  if (first == 10) return true;
  if (first == 172 && second >= 16 && second <= 31) return true;
  if (first == 192 && second == 168) return true;
  return false;
}

Cidr parse_cidr(const std::string& spec) {
  auto parts = split(spec, '/');
  if (!is_valid_ipv4(parts[0])) throw std::runtime_error("无效网段：" + spec);
  int bits = 32;
  if (parts.size() > 1) {
    char* end = nullptr;
    long v = std::strtol(parts[1].c_str(), &end, 10);
    if (!end || *end != '\0' || v < 0 || v > 32)
      throw std::runtime_error("无效网段：" + spec);
    bits = static_cast<int>(v);
  }
  uint32_t mask = bits == 0 ? 0u : (0xffffffffu << (32 - bits));
  Cidr net;
  net.spec = spec;
  net.bits = bits;
  net.network = ip_to_int(parts[0]) & mask;
  net.broadcast = net.network | (~mask);
  net.size = 1ULL << (32 - bits);
  return net;
}

std::vector<std::string> network_hosts(const Cidr& net) {
  std::vector<std::string> out;
  if (net.bits == 32) {
    out.push_back(int_to_ip(net.network));
    return out;
  }
  if (net.bits == 31) {
    out.push_back(int_to_ip(net.network));
    out.push_back(int_to_ip(net.broadcast));
    return out;
  }
  for (uint64_t n = static_cast<uint64_t>(net.network) + 1;
       n < static_cast<uint64_t>(net.broadcast); ++n)
    out.push_back(int_to_ip(static_cast<uint32_t>(n)));
  return out;
}

std::vector<std::string> local_ipv4_addresses() {
  std::vector<std::string> out;
#ifdef _WIN32
  ULONG size = 16384;
  std::vector<char> buf(size);
  PIP_ADAPTER_ADDRESSES addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
  ULONG ret = GetAdaptersAddresses(AF_INET,
                                   GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                       GAA_FLAG_SKIP_DNS_SERVER,
                                   nullptr, addrs, &size);
  if (ret == ERROR_BUFFER_OVERFLOW) {
    buf.resize(size);
    addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
    ret = GetAdaptersAddresses(AF_INET,
                               GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                   GAA_FLAG_SKIP_DNS_SERVER,
                               nullptr, addrs, &size);
  }
  if (ret == NO_ERROR) {
    for (auto a = addrs; a; a = a->Next) {
      for (auto ua = a->FirstUnicastAddress; ua; ua = ua->Next) {
        if (ua->Address.lpSockaddr->sa_family != AF_INET) continue;
        char ip[INET_ADDRSTRLEN] = {0};
        auto* sin = reinterpret_cast<sockaddr_in*>(ua->Address.lpSockaddr);
        inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip));
        std::string s(ip);
        if (is_private_ip(s) &&
            std::find(out.begin(), out.end(), s) == out.end())
          out.push_back(s);
      }
    }
  }
#else
  ifaddrs* ifs = nullptr;
  if (getifaddrs(&ifs) == 0) {
    for (ifaddrs* i = ifs; i; i = i->ifa_next) {
      if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
      char ip[INET_ADDRSTRLEN] = {0};
      auto* sin = reinterpret_cast<sockaddr_in*>(i->ifa_addr);
      inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip));
      std::string s(ip);
      if (is_private_ip(s) && std::find(out.begin(), out.end(), s) == out.end())
        out.push_back(s);
    }
    freeifaddrs(ifs);
  }
#endif
  return out;
}

bool tcp_probe(const std::string& ip, int port, int timeout_ms) {
  sock::startup();
#ifdef _WIN32
  SOCKET fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd == INVALID_SOCKET) return false;
#else
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
#endif
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  inet_pton(AF_INET, ip.c_str(), &addr.sin_addr);
#ifdef _WIN32
  u_long nb = 1;
  ioctlsocket(fd, FIONBIO, &nb);
  int r = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  bool ok = false;
  if (r == 0) {
    ok = true;
  } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(fd, &wfds);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    if (select(0, nullptr, &wfds, nullptr, &tv) > 0) {
      int err = 0;
      int len = sizeof(err);
      getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
      ok = (err == 0);
    }
  }
  closesocket(fd);
  return ok;
#else
  int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  int r = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  bool ok = false;
  if (r == 0) {
    ok = true;
  } else if (errno == EINPROGRESS) {
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(fd, &wfds);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    if (select(fd + 1, nullptr, &wfds, nullptr, &tv) > 0) {
      int err = 0;
      socklen_t len = sizeof(err);
      getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
      ok = (err == 0);
    }
  }
  ::close(fd);
  return ok;
#endif
}

bool tcp_alive(const std::string& ip, const std::vector<int>& ports,
               int timeout_ms) {
  for (int p : ports)
    if (tcp_probe(ip, p, timeout_ms)) return true;
  return false;
}

std::pair<bool, double> ping_host(const std::string& ip, int timeout_ms) {
  uint64_t t0 = now_ms();
  std::string ping = find_in_path("ping");
  bool ok = false;
  if (ping.empty()) {
    ok = tcp_alive(ip, {SMB_PORT, SSH_PORT}, timeout_ms);
  } else {
#if defined(_WIN32)
    std::vector<std::string> args = {ping, "-n", "1", "-w",
                                     std::to_string(timeout_ms), ip};
#elif defined(__APPLE__)
    std::vector<std::string> args = {ping, "-c", "1", "-W",
                                     std::to_string(timeout_ms), ip};
#else
    int sec = std::max(1, timeout_ms / 1000);
    std::vector<std::string> args = {ping, "-c", "1", "-W", std::to_string(sec),
                                     ip};
#endif
    ProcessResult r =
        run_process(args, nullptr, nullptr, std::max(1000, timeout_ms + 1000));
    if (!r.started)
      ok = tcp_alive(ip, {SMB_PORT, SSH_PORT}, timeout_ms);
    else
      ok = (r.exit_code == 0);
  }
  double dt = static_cast<double>(now_ms() - t0);
  return {ok, std::round(dt * 10.0) / 10.0};
}

std::vector<int> probe_ports(const std::string& ip, const std::vector<int>& ports,
                             int timeout_ms) {
  std::vector<int> open;
  for (int p : ports)
    if (tcp_probe(ip, p, timeout_ms)) open.push_back(p);
  return open;
}

std::string resolve_name(const std::string& ip) {
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  inet_pton(AF_INET, ip.c_str(), &addr.sin_addr);
  char host[NI_MAXHOST] = {0};
  if (getnameinfo(reinterpret_cast<sockaddr*>(&addr), sizeof(addr), host,
                  sizeof(host), nullptr, 0, NI_NAMEREQD) != 0)
    return "";
  std::string s(host);
  size_t dot = s.find('.');
  if (dot != std::string::npos) s = s.substr(0, dot);
  return s;
}

std::string netbios_name(const std::string& ip) {
#ifdef _WIN32
  std::string cmd = find_in_path("nbtstat");
  if (cmd.empty()) return "";
  std::vector<std::string> args = {cmd, "-A", ip};
#else
  std::string cmd = find_in_path("nmblookup");
  if (cmd.empty()) return "";
  std::vector<std::string> args = {cmd, "-A", ip};
#endif
  ProcessResult r = run_process(args, nullptr, nullptr, 1500);
  if (!r.started || r.exit_code != 0) return "";
  for (const auto& line : split(r.output, '\n')) {
    std::string name = regex_find_netbios(line);
    if (!name.empty() && name != "__MSBROWSE__") return name;
  }
  return "";
}

static std::map<std::string, std::string> read_arp_table() {
  std::map<std::string, std::string> table;
#ifdef _WIN32
  std::string arp = find_in_path("arp");
  if (arp.empty()) return table;
  std::vector<std::vector<std::string>> cmds = {{arp, "-a"}};
#elif defined(__APPLE__)
  std::string arp = find_in_path("arp");
  if (arp.empty()) return table;
  std::vector<std::vector<std::string>> cmds = {{arp, "-an"}};
#else
  std::vector<std::vector<std::string>> cmds;
  std::string ipcmd = find_in_path("ip");
  if (!ipcmd.empty()) cmds.push_back({ipcmd, "neigh"});
  std::string arp = find_in_path("arp");
  if (!arp.empty()) cmds.push_back({arp, "-an"});
#endif
  for (const auto& argv : cmds) {
    ProcessResult r = run_process(argv, nullptr, nullptr, 5000);
    if (!r.started || r.exit_code != 0) continue;
    for (const auto& line : split(r.output, '\n')) {
      std::string ip = regex_find_ipv4(line);
      std::string mac = normalize_mac(line);
      if (ip.empty() || mac.empty()) continue;
      if (table.count(ip)) continue;
      table[ip] = mac;
    }
    if (!table.empty()) break;
  }
  return table;
}

std::string read_arp_table_lookup(const std::string& ip) {
  auto t = read_arp_table();
  auto it = t.find(ip);
  return it == t.end() ? "" : it->second;
}

namespace {

template <typename Fn>
void map_limit(size_t count, int limit, Fn fn) {
  std::atomic<size_t> next{0};
  int workers = static_cast<int>(std::min<size_t>(
      static_cast<size_t>(std::max(1, limit)), std::max<size_t>(1, count)));
  std::vector<std::thread> threads;
  threads.reserve(static_cast<size_t>(workers));
  for (int w = 0; w < workers; ++w) {
    threads.emplace_back([&] {
      for (;;) {
        size_t i = next.fetch_add(1);
        if (i >= count) return;
        fn(i);
      }
    });
  }
  for (auto& t : threads) t.join();
}

Device device_from_host(const std::string& ip, double latency_ms,
                        const std::map<std::string, std::string>& arp) {
  std::string hostname = resolve_name(ip);
  std::string netbios = hostname.empty() ? netbios_name(ip) : "";
  std::vector<int> ports = probe_ports(ip, probe_port_list(), 350);
  DescribeOptions opts;
  opts.latency_ms = latency_ms;
  opts.hostname = hostname;
  opts.netbios = netbios;
  opts.ports = ports;
  auto it = arp.find(ip);
  if (it != arp.end()) opts.mac = it->second;
  return describe_device(ip, opts);
}

}  // namespace

std::vector<Device> scan_devices(const ScanOptions& opts) {
  auto log = [&](const std::string& kind, const std::string& text) {
    if (opts.on_log) opts.on_log(kind, text);
  };

  std::vector<Cidr> networks;
  if (!opts.subnet.empty()) {
    networks.push_back(parse_cidr(opts.subnet));
  } else {
    for (const auto& ip : local_ipv4_addresses()) {
      Cidr net = parse_cidr(ip + "/" + std::to_string(opts.prefix));
      bool dup = false;
      for (const auto& n : networks)
        if (n.network == net.network && n.bits == net.bits) dup = true;
      if (!dup) networks.push_back(net);
    }
  }
  if (networks.empty())
    throw std::runtime_error(
        "无法确定本机局域网网段，请手动指定（如 192.168.1.0/24）");

  auto own_list = local_ipv4_addresses();
  std::set<std::string> own(own_list.begin(), own_list.end());
  std::vector<std::string> hosts;
  std::set<std::string> host_set;
  std::string net_names;
  for (const auto& net : networks) {
    if (!is_private_ip(int_to_ip(net.network)))
      throw std::runtime_error("仅允许扫描私有网段：" + net.spec);
    if (net.size > MAX_SCAN_HOSTS)
      throw std::runtime_error("网段过大：" + net.spec + "（最多 " +
                               std::to_string(MAX_SCAN_HOSTS) + " 个地址）");
    if (!net_names.empty()) net_names += ", ";
    net_names += net.spec;
    for (const auto& ip : network_hosts(net)) {
      if (!own.count(ip) && !host_set.count(ip)) {
        hosts.push_back(ip);
        host_set.insert(ip);
      }
    }
  }

  log("SCAN", "扫描网段 " + net_names + "，共 " + std::to_string(hosts.size()) +
                  " 个地址");

  struct Alive {
    std::string ip;
    double lat = 0.0;
  };
  std::vector<Alive> alive;
  {
    std::vector<std::pair<bool, double>> pres(hosts.size());
    map_limit(hosts.size(), 64, [&](size_t i) {
      pres[i] = ping_host(hosts[i], 400);
    });
    for (size_t i = 0; i < hosts.size(); ++i)
      if (pres[i].first) alive.push_back({hosts[i], pres[i].second});
  }
  if (alive.empty()) {
    log("WARN", "ICMP 无响应，回退 TCP 探测（445/22）…");
    std::vector<char> ok(hosts.size(), 0);
    map_limit(hosts.size(), 64, [&](size_t i) {
      ok[i] = tcp_alive(hosts[i], {SMB_PORT, SSH_PORT}, 500) ? 1 : 0;
    });
    for (size_t i = 0; i < hosts.size(); ++i)
      if (ok[i]) alive.push_back({hosts[i], 0.0});
  }

  log("SCAN", "在线主机 " + std::to_string(alive.size()) +
                  " 台，读取邻居表并探测远程管理端口…");
  std::vector<Device> devices;
  if (alive.empty()) {
    log("WARN", "未发现在线设备：请确认设备与 Master 处于同一局域网");
    return devices;
  }

  auto arp = read_arp_table();
  if (!arp.empty())
    log("SCAN", "邻居表：" + std::to_string(arp.size()) + " 条 MAC 记录");

  std::vector<Device> results(alive.size());
  std::vector<char> got(alive.size(), 0);
  std::mutex dev_mtx;
  map_limit(alive.size(), 32, [&](size_t i) {
    try {
      Device d = device_from_host(alive[i].ip, alive[i].lat, arp);
      results[i] = d;
      got[i] = 1;
      std::lock_guard<std::mutex> lk(dev_mtx);
      if (opts.on_device) opts.on_device(d);
    } catch (const std::exception& e) {
      log("WARN", alive[i].ip + " 探测失败：" + e.what());
    }
  });
  for (size_t i = 0; i < alive.size(); ++i)
    if (got[i]) devices.push_back(results[i]);

  std::sort(devices.begin(), devices.end(), [](const Device& a, const Device& b) {
    return ip_to_int(a.ip) < ip_to_int(b.ip);
  });
  int ready = 0, candidates = 0;
  for (const auto& d : devices) {
    if (d.deployable) ++ready;
    if (d.candidate) ++candidates;
  }
  int hidden = static_cast<int>(devices.size()) - candidates;
  log("SCAN", "扫描完成：" + std::to_string(candidates) + " 台候选设备（" +
                  std::to_string(ready) + " 台可自动部署）；另有 " +
                  std::to_string(hidden) + " 台手机/打印机/路由器等非目标设备");
  return devices;
}

}  // namespace mahe
