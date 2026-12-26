// REST client of the session service (what Xenia does against :36000).
// Portable (BSD sockets / Winsock), no external libraries. Calls are synchronous
// with a short time limit: the server is on the local network.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rex::xam::online {

struct SessionInfo {
  std::string session_id;  // 16 digitos hex (XNKID), p. ej. "ae00ac3518673aa5"
  uint32_t flags = 0;
  uint32_t public_slots = 0;
  uint32_t private_slots = 0;
  uint32_t user_index = 0;
};

struct Registrant {
  uint64_t machine_id = 0;
  std::vector<uint64_t> xuids;
};

struct TitleServer {
  uint32_t address_net = 0;  // IPv4 in network order
  uint32_t flags = 0;
  std::string description;
};

class LiveApi {
 public:
  static bool Enabled();

  // GET /title/<id>/servers: title servers (for XTitleServerCreateEnumerator).
  static bool GetServers(std::vector<TitleServer>& out);

  // POST /players (once per start). Safe to call several times.
  static void EnsureRegistered();
  // POST /title/<id>/sessions
  static bool CreateSession(const SessionInfo& s);
  // POST .../join   |   POST .../prejoin   |   POST .../leave
  static bool Join(const std::string& session_id, const std::vector<uint64_t>& xuids,
                   const std::vector<bool>& private_slots);
  static bool Leave(const std::string& session_id, const std::vector<uint64_t>& xuids);
  // DELETE /title/<id>/sessions/<id>
  static bool Delete(const std::string& session_id);
  // GET .../arbitration -> machines and players in join order (host first).
  static bool GetArbitration(const std::string& session_id, std::vector<Registrant>& out);

  // Utilidades
  static std::string Hex16(uint64_t v);
  static std::string SessionIdFromBytes(const uint8_t* xnkid_8);
};

// Minimal HTTP/1.1 request. Returns the HTTP code (0 if the connection failed).
int HttpRequest(const std::string& host, uint16_t port, const std::string& method,
                const std::string& path, const std::string& body, std::string* response_body,
                int timeout_ms = 2500);

}  // namespace rex::xam::online
