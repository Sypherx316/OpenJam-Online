// Configuration and network identity of the online mode (portable).

// getenv/fopen: portable; MSVC marks them as deprecated (the PCH already includes <cstdlib>).
#if defined(__clang__)
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif

#include "xam/online/online_config.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

#include <filesystem>

#include <rex/logging/log_category.h>
#include <rex/platform.h>

#include "xam/categories.h"

#if REX_PLATFORM_WIN32
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <iphlpapi.h>
#include <ws2tcpip.h>
#elif REX_PLATFORM_LINUX || REX_PLATFORM_MAC
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#ifdef REX_STEAM_BRIDGE
#include "steam_bridge.h"
#endif

namespace rex::xam::online {

namespace {

bool UsableV4(uint32_t addr_net) {
  const uint8_t first = static_cast<uint8_t>(addr_net & 0xFF);  // red: primer octeto = byte bajo
  return addr_net != 0 && first != 127 && first != 169;
}

uint32_t ParseV4(const char* text) {
  if (!text || !*text) return 0;
  in_addr a{};
  return inet_pton(AF_INET, text, &a) == 1 ? a.s_addr : 0;
}

HostNetIdentity DetectIdentity() {
  HostNetIdentity r;
  r.ip_net = htonl(INADDR_LOOPBACK);
  const uint32_t wanted = ParseV4(std::getenv("OPENJAM_IP"));
#if REX_PLATFORM_WIN32
  ULONG size = 0;
  GetAdaptersInfo(nullptr, &size);
  if (size) {
    std::vector<uint8_t> buf(size);
    auto* info = reinterpret_cast<IP_ADAPTER_INFO*>(buf.data());
    if (GetAdaptersInfo(info, &size) == NO_ERROR) {
      for (auto* a = info; a && !r.real; a = a->Next) {
        if (a->AddressLength != 6) continue;
        for (auto* ip = &a->IpAddressList; ip && !r.real; ip = ip->Next) {
          const uint32_t addr = ParseV4(ip->IpAddress.String);
          if (!UsableV4(addr) || (wanted && addr != wanted)) continue;
          r.ip_net = addr;
          std::memcpy(r.mac, a->Address, 6);
          r.real = true;
        }
      }
    }
  }
#elif REX_PLATFORM_LINUX || REX_PLATFORM_MAC
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) == 0) {
    for (auto* a = list; a && !r.real; a = a->ifa_next) {
      if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
      if (!(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK)) continue;
      const uint32_t addr = reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr;
      if (!UsableV4(addr) || (wanted && addr != wanted)) continue;
      r.ip_net = addr;
      bool have_mac = false;
#if REX_PLATFORM_LINUX
      char path[160];
      std::snprintf(path, sizeof(path), "/sys/class/net/%s/address", a->ifa_name);
      if (FILE* f = std::fopen(path, "r")) {
        unsigned m[6];
        if (std::fscanf(f, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
          for (int i = 0; i < 6; ++i) r.mac[i] = static_cast<uint8_t>(m[i]);
          have_mac = true;
        }
        std::fclose(f);
      }
#endif
      if (!have_mac) {  // own MAC derived from the IP (unique on the LAN)
        r.mac[0] = 0x02;
        r.mac[1] = 0x4A;
        std::memcpy(r.mac + 2, &addr, 4);
      }
      r.real = true;
    }
    freeifaddrs(list);
  }
#endif
#ifdef REX_STEAM_BRIDGE
  if (const uint32_t virtual_ip = steam::VirtualIpNet()) {  // automatic: own identity per player
    r.ip_net = virtual_ip;
    r.mac[0] = 0x02; r.mac[1] = 0x4A;
    std::memcpy(r.mac + 2, &virtual_ip, 4);
    r.real = true;
  }
#endif
  return r;
}

std::string Trim(std::string s) {
  const char* ws = " \t\r\n\"'";
  const auto b = s.find_first_not_of(ws);
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

uint64_t ParseHex(const std::string& s) {
  if (s.empty()) return 0;
  return std::strtoull(s.c_str(), nullptr, 16);
}

OnlineConfig LoadConfig() {
  OnlineConfig c;
  std::string server, port, tag, tag2, xuid;

  std::ifstream ini("openjam_online.ini");
  for (std::string line; std::getline(ini, line);) {
    const auto eq = line.find('=');
    if (eq == std::string::npos || line[0] == '#' || line[0] == ';') continue;
    const std::string k = Trim(line.substr(0, eq)), v = Trim(line.substr(eq + 1));
    if (k == "server") server = v;
    else if (k == "port") port = v;
    else if (k == "gamertag") tag = v;
    else if (k == "gamertag2") tag2 = v;
    else if (k == "xuid") xuid = v;
    else if (k == "usuario") c.user = v;
    else if (k == "clave") c.password = v;
  }
  if (const char* e = std::getenv("OPENJAM_SERVER")) server = e;
  if (const char* e = std::getenv("OPENJAM_GAMERTAG")) tag = e;
  if (const char* e = std::getenv("OPENJAM_XUID")) xuid = e;

  // "host:port"
  if (const auto colon = server.rfind(':'); colon != std::string::npos) {
    port = server.substr(colon + 1);
    server.resize(colon);
  }
#ifdef REX_STEAM_BRIDGE
  // No ini and no server: if Steam is open online is automatic (local Blaze + Steam).
  if (server.empty() && steam::AutoLocal()) {
    server = "127.0.0.1";
    if (tag.empty()) {
      for (char ch : steam::PersonaName()) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == ' ';
        if (ok && tag.size() < 15) tag += ch;
      }
      if (tag.empty() || !((tag[0] >= 'a' && tag[0] <= 'z') || (tag[0] >= 'A' && tag[0] <= 'Z'))) tag = "Player" + tag;
      tag = tag.substr(0, 15);
    }
  }
#endif
  if (server.empty()) {  // no server: online off
    REXXAM_INFO("Online: OFF (no openjam_online.ini or OPENJAM_SERVER in {})",
                std::filesystem::current_path().string());
    return c;
  }

  c.enabled = true;
#ifdef REX_STEAM_BRIDGE
  steam::Enabled();  // starts Steam with the game if the ini asks for steam= (or it is automatic)
#endif
  c.server_host = server;
  if (!port.empty()) c.api_port = static_cast<uint16_t>(std::atoi(port.c_str()));

  // XUID: 0x0009 + 32 bits derived from the MAC => unique per PC and stable across starts.
  // A title rejects XUIDs with bits 54-55 set; 0x0009... does not have them.
  c.xuid = ParseHex(xuid);
  if (!c.xuid) {
    const auto& id = GetHostNetIdentity();
    uint32_t h = 2166136261u;
    for (uint8_t b : id.mac) h = (h ^ b) * 16777619u;
    c.xuid = 0x0009000000000000ull | h;
  }
  if (tag.empty()) tag = c.user;
  c.gamertag = tag.empty() ? ("Player" + XuidHex(c.xuid).substr(12)) : tag.substr(0, 15);
  c.gamertag2 = tag2.substr(0, 15);
  if (!c.gamertag2.empty()) REXXAM_INFO("Online: second local player {}", c.gamertag2);
  const auto& net = GetHostNetIdentity();
  REXXAM_INFO("Online: ON server={}:{} xuid={} gamertag={} ip={} mac={} real_adapter={}",
              c.server_host, c.api_port, XuidHex(c.xuid), c.gamertag, IpString(net.ip_net),
              MacHex(net), net.real);
  return c;
}

}  // namespace

const HostNetIdentity& GetHostNetIdentity() {
  static const HostNetIdentity ident = DetectIdentity();
  return ident;
}

const OnlineConfig& GetOnlineConfig() {
  static const OnlineConfig cfg = LoadConfig();
  return cfg;
}

std::string MacHex(const HostNetIdentity& id) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%02X%02X%02X%02X%02X%02X", id.mac[0], id.mac[1], id.mac[2],
                id.mac[3], id.mac[4], id.mac[5]);
  return buf;
}

std::string IpString(uint32_t ip_net) {
  in_addr a{};
  a.s_addr = ip_net;
  char buf[INET_ADDRSTRLEN] = {};
  inet_ntop(AF_INET, &a, buf, sizeof(buf));
  return buf;
}

std::string XuidHex(uint64_t xuid) {
  char buf[24];
  std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(xuid));
  return buf;
}

}  // namespace rex::xam::online
