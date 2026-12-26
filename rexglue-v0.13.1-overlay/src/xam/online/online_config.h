// Online mode configuration (portable: Windows, Linux, macOS).
//
// Online is only enabled if there is configuration; without it the runtime behaves as always.
//   * Environment variables: OPENJAM_SERVER=host[:port], OPENJAM_GAMERTAG, OPENJAM_XUID (hex),
//     OPENJAM_IP (forces the network adapter).
//   * File `openjam_online.ini` in the working directory, `key=value` lines:
//       server=192.0.2.10
//       port=36000
//       gamertag=MiNombre
//       xuid=0009000012345678
//       usuario=MyName          (server account, if it asks for one)
//       clave=MyPassword
#pragma once

#include <cstdint>
#include <string>

namespace rex::xam::online {

struct HostNetIdentity {
  uint32_t ip_net = 0;  // IPv4 in network order
  uint8_t mac[6] = {0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
  bool real = false;    // true if a real network adapter was found
};

struct OnlineConfig {
  bool enabled = false;
  std::string server_host;      // server IP or name (API + Blaze)
  uint16_t api_port = 36000;
  uint64_t xuid = 0;            // 0x0009........
  std::string gamertag;
  std::string gamertag2;        // second controller's player (empty: none)
  std::string user;             // server account (empty: no account)
  std::string password;         // not written to the log
  std::string title_id = "584111EC";
};

// Real network adapter (LAN IP + MAC). Computed only once.
const HostNetIdentity& GetHostNetIdentity();
const OnlineConfig& GetOnlineConfig();

std::string MacHex(const HostNetIdentity& id);   // "7C1E5267D7CF"
std::string IpString(uint32_t ip_net);            // "192.0.2.20"
std::string XuidHex(uint64_t xuid);               // "0009000012345678" (16 digitos)

}  // namespace rex::xam::online
