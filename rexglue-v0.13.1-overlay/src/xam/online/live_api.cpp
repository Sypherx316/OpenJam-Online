// REST client of the session service. Portable (Winsock / BSD sockets).

#include "xam/online/live_api.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <rex/logging/log_category.h>
#include <rex/platform.h>

#include "xam/categories.h"
#include "xam/online/online_config.h"

#if REX_PLATFORM_WIN32
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <ws2tcpip.h>
using sock_t = SOCKET;
static constexpr sock_t kBadSock = INVALID_SOCKET;
static void CloseSock(sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
static constexpr sock_t kBadSock = -1;
static void CloseSock(sock_t s) { close(s); }
#endif

namespace rex::xam::online {

static bool Send(const char* what, const char* method, const std::string& path,
                 const std::string& body, std::string* resp = nullptr);

namespace {

void NetInit() {
#if REX_PLATFORM_WIN32
  static std::once_flag once;
  std::call_once(once, [] {
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
  });
#endif
}

void SetTimeouts(sock_t s, int ms) {
#if REX_PLATFORM_WIN32
  DWORD t = static_cast<DWORD>(ms);
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&t), sizeof(t));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&t), sizeof(t));
#else
  timeval tv{ms / 1000, (ms % 1000) * 1000};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

// connect() with a time limit.
bool ConnectTimeout(sock_t s, const sockaddr* addr, int len, int ms) {
#if REX_PLATFORM_WIN32
  u_long nb = 1;
  ioctlsocket(s, FIONBIO, &nb);
  int rc = connect(s, addr, len);
  if (rc != 0 && WSAGetLastError() != WSAEWOULDBLOCK) return false;
  if (rc != 0) {
    fd_set w, e;
    FD_ZERO(&w);
    FD_ZERO(&e);
    FD_SET(s, &w);
    FD_SET(s, &e);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    if (select(0, nullptr, &w, &e, &tv) <= 0 || FD_ISSET(s, &e)) return false;
  }
  nb = 0;
  ioctlsocket(s, FIONBIO, &nb);
  return true;
#else
  const int flags = fcntl(s, F_GETFL, 0);
  fcntl(s, F_SETFL, flags | O_NONBLOCK);
  int rc = connect(s, addr, static_cast<socklen_t>(len));
  if (rc != 0) {
    pollfd p{s, POLLOUT, 0};
    if (errno != EINPROGRESS || poll(&p, 1, ms) <= 0) return false;
    int err = 0;
    socklen_t el = sizeof(err);
    getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el);
    if (err != 0) return false;
  }
  fcntl(s, F_SETFL, flags);
  return true;
#endif
}

// ---- Minimal JSON (only what we send / receive) ----------------------------------------

std::string JsonEscape(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c == '"' || c == '\\') {
      o += '\\';
      o += c;
    } else if (static_cast<unsigned char>(c) < 0x20) {
      o += ' ';
    } else {
      o += c;
    }
  }
  return o;
}

std::string XuidArray(const std::vector<uint64_t>& xuids) {
  std::string o = "[";
  for (size_t i = 0; i < xuids.size(); ++i) {
    if (i) o += ",";
    o += "\"" + LiveApi::Hex16(xuids[i]) + "\"";
  }
  return o + "]";
}

// Next string "..." after `key` (looks for "key" ':' "value") from pos.
bool NextString(const std::string& js, const char* key, size_t& pos, std::string& out) {
  const std::string k = std::string("\"") + key + "\"";
  const size_t at = js.find(k, pos);
  if (at == std::string::npos) return false;
  size_t q1 = js.find('"', js.find(':', at + k.size()) + 1);
  if (q1 == std::string::npos) return false;
  const size_t q2 = js.find('"', q1 + 1);
  if (q2 == std::string::npos) return false;
  out = js.substr(q1 + 1, q2 - q1 - 1);
  pos = q2 + 1;
  return true;
}

uint64_t HexToU64(const std::string& s) { return std::strtoull(s.c_str(), nullptr, 16); }

std::string SessionPath(const std::string& id) {
  return "/title/" + GetOnlineConfig().title_id + "/sessions/" + id;
}

std::atomic<bool> g_registered{false};

}  // namespace

// -------------------------------------------------------------------------------------------

int HttpRequest(const std::string& host, uint16_t port, const std::string& method,
                const std::string& path, const std::string& body, std::string* response_body,
                int timeout_ms) {
  NetInit();
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
    return 0;
  }
  sock_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (s == kBadSock) {
    freeaddrinfo(res);
    return 0;
  }
  SetTimeouts(s, timeout_ms);
  const bool ok = ConnectTimeout(s, res->ai_addr, static_cast<int>(res->ai_addrlen), timeout_ms);
  freeaddrinfo(res);
  if (!ok) {
    CloseSock(s);
    return 0;
  }

  std::string req = method + " " + path + " HTTP/1.1\r\nHost: " + host + ":" +
                    std::to_string(port) + "\r\nConnection: close\r\nAccept: application/json\r\n";
  if (method != "GET") {
    req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
           "\r\n";
  }
  req += "\r\n" + body;
  size_t sent = 0;
  while (sent < req.size()) {
    const int n = static_cast<int>(send(s, req.data() + sent, static_cast<int>(req.size() - sent), 0));
    if (n <= 0) {
      CloseSock(s);
      return 0;
    }
    sent += static_cast<size_t>(n);
  }

  std::string raw;
  char buf[4096];
  for (;;) {
    const int n = static_cast<int>(recv(s, buf, sizeof(buf), 0));
    if (n <= 0) break;
    raw.append(buf, static_cast<size_t>(n));
    if (raw.size() > (1u << 20)) break;
  }
  CloseSock(s);

  int code = 0;
  if (raw.compare(0, 5, "HTTP/") == 0) {
    const size_t sp = raw.find(' ');
    if (sp != std::string::npos) code = std::atoi(raw.c_str() + sp + 1);
  }
  if (response_body) {
    const size_t hdr = raw.find("\r\n\r\n");
    *response_body = hdr == std::string::npos ? std::string() : raw.substr(hdr + 4);
  }
  return code;
}

// -------------------------------------------------------------------------------------------

bool LiveApi::Enabled() { return GetOnlineConfig().enabled; }

std::string LiveApi::Hex16(uint64_t v) { return XuidHex(v); }

std::string LiveApi::SessionIdFromBytes(const uint8_t* b) {
  char out[17];
  std::snprintf(out, sizeof(out), "%02x%02x%02x%02x%02x%02x%02x%02x", b[0], b[1], b[2], b[3], b[4],
                b[5], b[6], b[7]);
  return out;
}

static bool Send(const char* what, const char* method, const std::string& path,
                 const std::string& body, std::string* resp) {
  const auto& cfg = GetOnlineConfig();
  const int code = HttpRequest(cfg.server_host, cfg.api_port, method, path, body, resp);
  const bool ok = code >= 200 && code < 300;
  REXXAM_INFO("Online {} {} {} -> HTTP {}", what, method, path, code);
  return ok;
}

void LiveApi::EnsureRegistered() {
  if (!Enabled() || g_registered.exchange(true)) return;
  const auto& cfg = GetOnlineConfig();
  const auto& id = GetHostNetIdentity();
  const std::string mac = MacHex(id);
  // machineId: 0xFA + 7 bytes derived from the MAC (stable and unique per PC).
  const std::string machine = "FA00" + mac;
  const std::string body = std::string("{\"xuid\":\"") + XuidHex(cfg.xuid) + "\",\"gamertag\":\"" +
                           JsonEscape(cfg.gamertag) + "\",\"machineId\":\"" + machine +
                           "\",\"hostAddress\":\"" + IpString(id.ip_net) +
                           "\",\"macAddress\":\"" + mac + "\",\"port\":" +
                           std::to_string(cfg.api_port) +
                           (cfg.user.empty() ? std::string()
                                             : ",\"usuario\":\"" + JsonEscape(cfg.user) +
                                                   "\",\"clave\":\"" + JsonEscape(cfg.password) + "\"") +
                           "}";
  // if the server does not answer or rejects the account, try again later
  if (!Send("register", "POST", "/players", body, nullptr)) g_registered = false;
}

bool LiveApi::GetServers(std::vector<TitleServer>& out) {
  out.clear();
  if (!Enabled()) return false;
  EnsureRegistered();
  std::string js;
  if (!Send("servers", "GET", "/title/" + GetOnlineConfig().title_id + "/servers", "", &js)) {
    return false;
  }
  // [{"address":"192.0.2.10","flags":0,"description":"NBAJAM"},...]
  for (size_t open = js.find('{'); open != std::string::npos; open = js.find('{', open + 1)) {
    const size_t close = js.find('}', open);
    if (close == std::string::npos) break;
    const std::string obj = js.substr(open, close - open + 1);
    size_t pos = 0;
    std::string address;
    in_addr parsed{};
    if (!NextString(obj, "address", pos, address) ||
        inet_pton(AF_INET, address.c_str(), &parsed) != 1) {
      continue;
    }
    TitleServer server;
    server.address_net = parsed.s_addr;
    if (const size_t f = obj.find("\"flags\""); f != std::string::npos) {
      if (const size_t colon = obj.find(':', f); colon != std::string::npos) {
        server.flags = static_cast<uint32_t>(std::strtoul(obj.c_str() + colon + 1, nullptr, 10));
      }
    }
    pos = 0;
    NextString(obj, "description", pos, server.description);
    out.push_back(std::move(server));
  }
  return true;
}

bool LiveApi::CreateSession(const SessionInfo& s) {
  if (!Enabled()) return false;
  EnsureRegistered();
  const auto& cfg = GetOnlineConfig();
  const auto& id = GetHostNetIdentity();
  const std::string body =
      std::string("{\"sessionId\":\"") + s.session_id + "\",\"xuid\":\"" + XuidHex(cfg.xuid) +
      "\",\"title\":\"NBA JAM: OFE\",\"mediaId\":\"224E5B81\",\"version\":\"0.0.0.2\",\"flags\":" +
      std::to_string(s.flags) + ",\"publicSlotsCount\":" + std::to_string(s.public_slots) +
      ",\"privateSlotsCount\":" + std::to_string(s.private_slots) +
      ",\"userIndex\":" + std::to_string(s.user_index) + ",\"hostAddress\":\"" +
      IpString(id.ip_net) + "\",\"macAddress\":\"" + MacHex(id) +
      "\",\"port\":" + std::to_string(cfg.api_port) + "}";
  return Send("session", "POST", "/title/" + cfg.title_id + "/sessions", body);
}

bool LiveApi::Join(const std::string& session_id, const std::vector<uint64_t>& xuids,
                   const std::vector<bool>& private_slots) {
  if (!Enabled()) return false;
  std::string priv = "[";
  for (size_t i = 0; i < xuids.size(); ++i) {
    if (i) priv += ",";
    priv += (i < private_slots.size() && private_slots[i]) ? "true" : "false";
  }
  priv += "]";
  return Send("join", "POST", SessionPath(session_id) + "/join",
              "{\"xuids\":" + XuidArray(xuids) + ",\"privateSlots\":" + priv + "}");
}

bool LiveApi::Leave(const std::string& session_id, const std::vector<uint64_t>& xuids) {
  if (!Enabled()) return false;
  return Send("leave", "POST", SessionPath(session_id) + "/leave",
              "{\"xuids\":" + XuidArray(xuids) + "}");
}

bool LiveApi::Delete(const std::string& session_id) {
  if (!Enabled()) return false;
  return Send("delete", "DELETE", SessionPath(session_id), "");
}

bool LiveApi::GetArbitration(const std::string& session_id, std::vector<Registrant>& out) {
  out.clear();
  if (!Enabled()) return false;
  std::string js;
  if (!Send("arbitration", "GET", SessionPath(session_id) + "/arbitration", "", &js)) return false;
  // {"totalPlayers":n,"machines":[{"id":"<hex>","players":[{"xuid":"<hex>"},...]},...]}
  size_t pos = js.find("\"machines\"");
  if (pos == std::string::npos) return true;  // no machines: 0 participants
  while (true) {
    const size_t id_at = js.find("\"id\"", pos);
    if (id_at == std::string::npos) break;
    size_t p = id_at;
    std::string id;
    if (!NextString(js, "id", p, id)) break;
    const size_t next_machine = js.find("\"id\"", p);
    Registrant r;
    r.machine_id = HexToU64(id);
    for (;;) {
      size_t q = p;
      std::string x;
      if (!NextString(js, "xuid", q, x)) break;
      if (next_machine != std::string::npos && js.find("\"xuid\"", p) > next_machine) break;
      r.xuids.push_back(HexToU64(x));
      p = q;
    }
    out.push_back(std::move(r));
    pos = (next_machine == std::string::npos) ? js.size() : next_machine;
    if (next_machine == std::string::npos) break;
  }
  return true;
}

}  // namespace rex::xam::online
