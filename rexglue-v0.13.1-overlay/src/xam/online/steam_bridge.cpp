#define _CRT_SECURE_NO_WARNINGS 1
#if defined(__clang__)
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Wformat-security"
#pragma clang diagnostic ignored "-Wformat-nonliteral"
#pragma clang diagnostic ignored "-Wunused-parameter"
#endif
#include "steam_bridge.h"

#include <steam/steam_api.h>
#include <steam/isteamnetworkingmessages.h>
#include <steam/isteamnetworkingutils.h>

#include <atomic>
#include <chrono>
#include <vector>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
using sock_t = SOCKET;
static void CloseSock(sock_t s) { closesocket(s); }
static void SetNonBlock(sock_t s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
static bool WouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
static constexpr sock_t INVALID_SOCKET = -1;
static void CloseSock(sock_t s) { close(s); }
static void SetNonBlock(sock_t s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
static bool WouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN; }
#endif

namespace rex::xam::online::steam {
namespace {

constexpr int kChannel = 7;  // own channel of Steam Networking Messages

std::atomic<bool> g_enabled{false};
std::atomic<uint64_t> g_peer{0};
std::mutex g_mu;
sock_t g_inject = INVALID_SOCKET;   // bound to 127.77.0.1:port
uint16_t g_inject_port = 0;
std::atomic<uint32_t> g_server_ip{0};
std::atomic<uint64_t> g_sent{0}, g_recv{0}, g_dropped{0};

void Log(const char* fmt, auto... a) {
  std::FILE* f = std::fopen("steam_bridge.log", "a");
  if (!f) return;
  std::fprintf(f, fmt, a...);
  std::fputc('\n', f);
  std::fclose(f);
}

std::string Trim(std::string s) {
  const char* ws = " \t\r\n\"'";
  const auto b = s.find_first_not_of(ws);
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

struct Lobby {
  bool host = false;
  CSteamID lobby, peer;
  bool in_lobby = false, retry = false, failed = false;
  CCallResult<Lobby, LobbyCreated_t> create_res;
  CCallResult<Lobby, LobbyMatchList_t> list_res;
  CCallResult<Lobby, LobbyEnter_t> enter_res;
  STEAM_CALLBACK(Lobby, OnSessionRequest, SteamNetworkingMessagesSessionRequest_t);
  STEAM_CALLBACK(Lobby, OnSessionFailed, SteamNetworkingMessagesSessionFailed_t);
  STEAM_CALLBACK(Lobby, OnMemberChange, LobbyChatUpdate_t);

  void Create() {
    create_res.Set(SteamMatchmaking()->CreateLobby(k_ELobbyTypePublic, 2), this, &Lobby::OnCreate);
  }
  void OnCreate(LobbyCreated_t* r, bool io) {
    if (io || r->m_eResult != k_EResultOK) { Log("lobby: could not be created (%d)", (int)r->m_eResult); failed = true; return; }
    lobby = CSteamID(r->m_ulSteamIDLobby);
    SteamMatchmaking()->SetLobbyData(lobby, "openjam", "1");
    SteamMatchmaking()->SetLobbyData(lobby, "ver", "puente1");
    in_lobby = true;
    Log("lobby created %llu; waiting for the rival", (unsigned long long)lobby.ConvertToUint64());
  }
  void Search() {
    SteamMatchmaking()->AddRequestLobbyListDistanceFilter(k_ELobbyDistanceFilterWorldwide);
    SteamMatchmaking()->AddRequestLobbyListStringFilter("openjam", "1", k_ELobbyComparisonEqual);
    SteamMatchmaking()->AddRequestLobbyListStringFilter("ver", "puente1", k_ELobbyComparisonEqual);
    list_res.Set(SteamMatchmaking()->RequestLobbyList(), this, &Lobby::OnList);
  }
  void OnList(LobbyMatchList_t* r, bool io) {
    if (io || r->m_nLobbiesMatching == 0) { retry = true; return; }
    enter_res.Set(SteamMatchmaking()->JoinLobby(SteamMatchmaking()->GetLobbyByIndex(0)), this, &Lobby::OnEnter);
  }
  void OnEnter(LobbyEnter_t* r, bool io) {
    if (io || r->m_EChatRoomEnterResponse != k_EChatRoomEnterResponseSuccess) { retry = true; return; }
    lobby = CSteamID(r->m_ulSteamIDLobby);
    peer = SteamMatchmaking()->GetLobbyOwner(lobby);
    in_lobby = true;
    g_peer = peer.ConvertToUint64();
    Log("in lobby %llu; rival %llu", (unsigned long long)lobby.ConvertToUint64(), (unsigned long long)g_peer.load());
  }
};

void Lobby::OnSessionRequest(SteamNetworkingMessagesSessionRequest_t* r) {
  SteamNetworkingMessages()->AcceptSessionWithUser(r->m_identityRemote);
}
void Lobby::OnSessionFailed(SteamNetworkingMessagesSessionFailed_t* r) {
  Log("sesion Steam fallida: %s", r->m_info.m_szEndDebug);
}
void Lobby::OnMemberChange(LobbyChatUpdate_t* r) {
  if (!host || r->m_ulSteamIDLobby != lobby.ConvertToUint64()) return;
  // the host takes as rival the first member that is not itself
  const int n = SteamMatchmaking()->GetNumLobbyMembers(lobby);
  const CSteamID me = SteamUser()->GetSteamID();
  for (int i = 0; i < n; i++) {
    CSteamID m = SteamMatchmaking()->GetLobbyMemberByIndex(lobby, i);
    if (m != me) { g_peer = m.ConvertToUint64(); Log("rival (anfitrion) %llu", (unsigned long long)g_peer.load()); return; }
  }
}

bool EnsureInjectSocket(uint16_t port) {
  std::lock_guard lk(g_mu);
  if (g_inject != INVALID_SOCKET && g_inject_port == port) return true;
  if (g_inject != INVALID_SOCKET) { CloseSock(g_inject); g_inject = INVALID_SOCKET; }
  sock_t s = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (s == INVALID_SOCKET) return false;
  int one = 1;
  ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(kVirtualIp);
  if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
    Log("could not bind 127.77.0.1:%u (is the game using another source?)", port);
    CloseSock(s);
    return false;
  }
  g_inject = s;
  g_inject_port = port;
  Log("socket de inyeccion listo en 127.77.0.1:%u", port);
  return true;
}

void Inject(const void* data, int len, uint16_t port) {
  if (!EnsureInjectSocket(port)) return;
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(port);
  to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ::sendto(g_inject, static_cast<const char*>(data), len, 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
}

// ---------------------------------------------------------------------------------------------
// Automatic mode (no own server): each PC runs its own local Blaze (openjam_blaze) and
// this bridge lends it Steam. Local link protocol (127.0.0.1:36999, TCP):
//   trama = largo(4, BE) + tipo(1) + datos
//   blaze -> bridge: 'I' asks for my SteamID and name | 'H' on(1) t(8): announce/remove my search
//                    'F' find hosts | 'S' id(8)+bytes: send through Steam | 'P' id(8): UDP rival
//   bridge -> blaze: 'i' id(8)+name | 'f' n(4) + n*(id(8)+t(8)) | 'r' id(8)+received bytes
constexpr int kFedChannel = 8;
constexpr uint16_t kControlPort = 36999;
constexpr uint64_t kMaxFedMessage = 400 * 1024;

std::atomic<bool> g_auto{false};
uint64_t g_my_id = 0;
std::string g_my_name;

struct Fed {
  CSteamID lobby;
  bool want_ad = false, ad_pending = false, in_lobby = false, find_pending = false;
  uint64_t ad_t = 0;
  std::vector<std::pair<uint64_t, uint64_t>> found;
  bool find_done = false;
  CCallResult<Fed, LobbyCreated_t> create_res;
  CCallResult<Fed, LobbyMatchList_t> list_res;
  STEAM_CALLBACK(Fed, OnSessionRequest, SteamNetworkingMessagesSessionRequest_t);
  STEAM_CALLBACK(Fed, OnSessionFailed, SteamNetworkingMessagesSessionFailed_t);

  void Advertise(bool on, uint64_t t) {
    want_ad = on;
    if (!on) {
      if (in_lobby) { SteamMatchmaking()->LeaveLobby(lobby); in_lobby = false; Log("anuncio retirado"); }
      return;
    }
    ad_t = t;
    if (in_lobby || ad_pending) return;
    ad_pending = true;
    create_res.Set(SteamMatchmaking()->CreateLobby(k_ELobbyTypePublic, 2), this, &Fed::OnCreate);
  }
  void OnCreate(LobbyCreated_t* r, bool io) {
    ad_pending = false;
    if (io || r->m_eResult != k_EResultOK) { Log("advert: could not be created (%d)", (int)r->m_eResult); return; }
    CSteamID l(r->m_ulSteamIDLobby);
    if (!want_ad) { SteamMatchmaking()->LeaveLobby(l); return; }
    lobby = l;
    in_lobby = true;
    char num[32];
    SteamMatchmaking()->SetLobbyData(lobby, "openjam", "1");
    SteamMatchmaking()->SetLobbyData(lobby, "ver", "fed1");
    SteamMatchmaking()->SetLobbyData(lobby, "waiting", "1");
    std::snprintf(num, sizeof(num), "%llu", (unsigned long long)g_my_id);
    SteamMatchmaking()->SetLobbyData(lobby, "owner", num);
    std::snprintf(num, sizeof(num), "%llu", (unsigned long long)ad_t);
    SteamMatchmaking()->SetLobbyData(lobby, "t", num);
    Log("anuncio creado %llu (t=%llu)", (unsigned long long)lobby.ConvertToUint64(), (unsigned long long)ad_t);
  }
  void Find() {
    if (find_pending) return;
    find_pending = true;
    SteamMatchmaking()->AddRequestLobbyListDistanceFilter(k_ELobbyDistanceFilterWorldwide);
    SteamMatchmaking()->AddRequestLobbyListStringFilter("openjam", "1", k_ELobbyComparisonEqual);
    SteamMatchmaking()->AddRequestLobbyListStringFilter("ver", "fed1", k_ELobbyComparisonEqual);
    SteamMatchmaking()->AddRequestLobbyListStringFilter("waiting", "1", k_ELobbyComparisonEqual);
    list_res.Set(SteamMatchmaking()->RequestLobbyList(), this, &Fed::OnList);
  }
  void OnList(LobbyMatchList_t* r, bool io) {
    find_pending = false;
    found.clear();
    if (!io) {
      for (uint32 i = 0; i < r->m_nLobbiesMatching; i++) {
        CSteamID l = SteamMatchmaking()->GetLobbyByIndex(i);
        const uint64_t owner = std::strtoull(SteamMatchmaking()->GetLobbyData(l, "owner"), nullptr, 10);
        const uint64_t t = std::strtoull(SteamMatchmaking()->GetLobbyData(l, "t"), nullptr, 10);
        if (owner && owner != g_my_id) found.emplace_back(owner, t);
      }
    }
    find_done = true;
  }
};
void Fed::OnSessionRequest(SteamNetworkingMessagesSessionRequest_t* r) {
  SteamNetworkingMessages()->AcceptSessionWithUser(r->m_identityRemote);
}
void Fed::OnSessionFailed(SteamNetworkingMessagesSessionFailed_t* r) {
  Log("sesion Steam fallida: %s", r->m_info.m_szEndDebug);
}

struct Control {
  sock_t listen_sock = INVALID_SOCKET, client = INVALID_SOCKET;
  std::string inbuf;

  bool Open() {
    listen_sock = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_sock == INVALID_SOCKET) return false;
    int one = 1;
    ::setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(kControlPort);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(listen_sock, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 || ::listen(listen_sock, 2) != 0) {
      Log("local link: could not open 127.0.0.1:%u", kControlPort);
      CloseSock(listen_sock); listen_sock = INVALID_SOCKET;
      return false;
    }
    SetNonBlock(listen_sock);
    return true;
  }
  void Send(char type, const void* data, size_t n) {
    if (client == INVALID_SOCKET) return;
    std::string f(5 + n, '\0');
    const uint32_t len = static_cast<uint32_t>(1 + n);
    f[0] = char(len >> 24); f[1] = char(len >> 16); f[2] = char(len >> 8); f[3] = char(len);
    f[4] = type;
    if (n) std::memcpy(&f[5], data, n);
    size_t off = 0;
    int spins = 0;
    while (off < f.size()) {  // the socket is non-blocking: retry a little
      const int w = ::send(client, f.data() + off, static_cast<int>(f.size() - off), 0);
      if (w > 0) { off += static_cast<size_t>(w); spins = 0; continue; }
      if (w < 0 && WouldBlock() && ++spins < 2000) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
      CloseSock(client); client = INVALID_SOCKET; inbuf.clear();
      return;
    }
  }
  // Returns a complete frame (type + data) or false.
  bool Poll(std::string& frame) {
    if (client == INVALID_SOCKET) {
      sock_t c = ::accept(listen_sock, nullptr, nullptr);
      if (c == INVALID_SOCKET) return false;
      SetNonBlock(c);
      client = c;
      inbuf.clear();
      Log("local link: the local Blaze connected");
      return false;
    }
    char buf[65536];
    const int n = ::recv(client, buf, sizeof(buf), 0);
    if (n > 0) inbuf.append(buf, static_cast<size_t>(n));
    else if (n == 0 || !WouldBlock()) {
      CloseSock(client); client = INVALID_SOCKET; inbuf.clear();
      Log("local link: the local Blaze disconnected");
      g_peer = 0;
      return false;
    }
    if (inbuf.size() < 4) return false;
    const uint32_t len = (uint8_t(inbuf[0]) << 24) | (uint8_t(inbuf[1]) << 16) | (uint8_t(inbuf[2]) << 8) | uint8_t(inbuf[3]);
    if (len == 0 || len > 4u * 1024 * 1024) { CloseSock(client); client = INVALID_SOCKET; inbuf.clear(); return false; }
    if (inbuf.size() < 4 + len) return false;
    frame.assign(inbuf, 4, len);
    inbuf.erase(0, 4 + len);
    return true;
  }
};

uint64_t Be64(const char* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; i++) v = (v << 8) | uint8_t(p[i]);
  return v;
}
void PutBe64(std::string& s, uint64_t v) {
  for (int i = 7; i >= 0; i--) s.push_back(char(v >> (8 * i)));
}

void Worker(std::string mode, uint64_t fixed_peer) {
  const bool automatic = (mode == "auto");
  if (!automatic) {
    if (!SteamAPI_Init()) { Log("SteamAPI_Init failed (Steam closed or steam_appid.txt missing)"); return; }
    Log("Steam OK: %s (%llu) modo=%s", SteamFriends()->GetPersonaName(),
        (unsigned long long)SteamUser()->GetSteamID().ConvertToUint64(), mode.c_str());
  }
  SteamNetworkingUtils()->InitRelayNetworkAccess();
  Lobby lob;
  Fed fed;
  Control control;
  lob.host = (mode == "host");
  if (automatic) {
    if (!control.Open()) return;
  } else if (fixed_peer) g_peer = fixed_peer;
  else if (lob.host) lob.Create();
  else lob.Search();

  auto last_stat = std::chrono::steady_clock::now();
  auto last_search = last_stat;
  while (true) {
    SteamAPI_RunCallbacks();
    SteamNetworkingMessage_t* m[16];
    int n = SteamNetworkingMessages()->ReceiveMessagesOnChannel(kChannel, m, 16);
    for (int i = 0; i < n; i++) {
      // format: 2 port bytes (network order) + datagram
      if (m[i]->m_cbSize > 2) {
        const uint8_t* p = static_cast<const uint8_t*>(m[i]->m_pData);
        const uint16_t port = static_cast<uint16_t>((p[0] << 8) | p[1]);
        Inject(p + 2, static_cast<int>(m[i]->m_cbSize) - 2, port);
        g_recv++;
      }
      m[i]->Release();
    }
    int busy = n;
    if (automatic) {
      // messages from the other player's Blaze -> my local Blaze
      const int k = SteamNetworkingMessages()->ReceiveMessagesOnChannel(kFedChannel, m, 16);
      for (int i = 0; i < k; i++) {
        std::string payload;
        PutBe64(payload, m[i]->m_identityPeer.GetSteamID64());
        payload.append(static_cast<const char*>(m[i]->m_pData), static_cast<size_t>(m[i]->m_cbSize));
        control.Send('r', payload.data(), payload.size());
        m[i]->Release();
      }
      busy += k;
      std::string f;
      while (control.Poll(f)) {
        busy++;
        const char type = f[0];
        const char* d = f.data() + 1;
        const size_t dn = f.size() - 1;
        if (type == 'I') {
          std::string r;
          PutBe64(r, g_my_id);
          r += g_my_name;
          control.Send('i', r.data(), r.size());
        } else if (type == 'H' && dn >= 9) {
          fed.Advertise(d[0] != 0, Be64(d + 1));
        } else if (type == 'F') {
          fed.find_done = false;
          fed.Find();
        } else if (type == 'S' && dn >= 8 && dn - 8 <= kMaxFedMessage) {
          SteamNetworkingIdentity id;
          id.SetSteamID64(Be64(d));
          SteamNetworkingMessages()->SendMessageToUser(id, d + 8, static_cast<uint32>(dn - 8),
                                                       k_nSteamNetworkingSend_Reliable, kFedChannel);
        } else if (type == 'P' && dn >= 8) {
          g_peer = Be64(d);
          Log("rival UDP = %llu", (unsigned long long)g_peer.load());
        }
      }
      if (fed.find_done) {
        fed.find_done = false;
        std::string r;
        const uint32_t c = static_cast<uint32_t>(fed.found.size());
        r.push_back(char(c >> 24)); r.push_back(char(c >> 16)); r.push_back(char(c >> 8)); r.push_back(char(c));
        for (auto& e : fed.found) { PutBe64(r, e.first); PutBe64(r, e.second); }
        control.Send('f', r.data(), r.size());
      }
    }
    const auto now = std::chrono::steady_clock::now();
    if (!automatic && !fixed_peer && !lob.host && lob.retry && now - last_search > std::chrono::seconds(2)) {
      lob.retry = false; last_search = now; lob.Search();
    }
    if (now - last_stat > std::chrono::seconds(10)) {
      last_stat = now;
      Log("estado: rival=%llu enviados=%llu recibidos=%llu descartados=%llu",
          (unsigned long long)g_peer.load(), (unsigned long long)g_sent.load(),
          (unsigned long long)g_recv.load(), (unsigned long long)g_dropped.load());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(busy ? 0 : 2));
  }
}

#ifdef _WIN32
std::wstring ExeDir() {
  wchar_t path[MAX_PATH * 2];
  const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
  std::wstring s(path, n);
  return s.substr(0, s.find_last_of(L"\\/"));
}
#endif

// Starts the local Blaze next to the game (if it exists next to the exe). It dies with the game: the game closes
// the link and it exits by itself; on Windows it also goes in a job that closes with the process.
void LaunchLocalBlaze() {
#ifdef _WIN32
  const std::wstring dir = ExeDir();
  const std::wstring exe = dir + L"\\openjam_blaze.exe";
  if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
    Log("no openjam_blaze.exe next to the game: no local Blaze");
    return;
  }
  static HANDLE job = CreateJobObjectW(nullptr, nullptr);
  if (job) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
  }
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  std::wstring cmd = L"\"" + exe + L"\"";
  if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                     nullptr, dir.c_str(), &si, &pi)) {
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Log("Blaze local arrancado");
  } else {
    Log("could not start openjam_blaze.exe (%lu)", GetLastError());
  }
#else
  char self[4096] = {};
  const ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
  if (n <= 0) return;
  std::string dir(self, static_cast<size_t>(n));
  dir = dir.substr(0, dir.find_last_of('/'));
  const std::string exe = dir + "/openjam_blaze";
  if (access(exe.c_str(), X_OK) != 0) { Log("no openjam_blaze next to the game: no local Blaze"); return; }
  const pid_t pid = fork();
  if (pid == 0) {
    setsid();
    if (chdir(dir.c_str()) != 0) _exit(1);
    execl(exe.c_str(), exe.c_str(), static_cast<char*>(nullptr));
    _exit(1);
  }
  Log("Blaze local arrancado (pid %d)", (int)pid);
#endif
}

void Start() {
  std::string mode;
  uint64_t peer = 0;
  bool has_server = std::getenv("OPENJAM_SERVER") != nullptr;
  std::ifstream ini("openjam_online.ini");
  for (std::string line; std::getline(ini, line);) {
    const auto eq = line.find('=');
    if (eq == std::string::npos || line[0] == '#' || line[0] == ';') continue;
    const std::string k = Trim(line.substr(0, eq)), v = Trim(line.substr(eq + 1));
    if (k == "steam") mode = v;
    else if (k == "server") {
      in_addr a{};
      std::string h = v.substr(0, v.find(':'));
      if (!h.empty()) has_server = true;
      if (inet_pton(AF_INET, h.c_str(), &a) == 1) g_server_ip = ntohl(a.s_addr);
    }
    else if (k == "steam_peer") peer = std::strtoull(v.c_str(), nullptr, 10);
  }
  const bool legacy = (mode == "host" || mode == "join" || peer != 0);
  if (!legacy && (has_server || mode == "off")) return;  // own server / turned off by hand
#ifdef _WIN32
  WSADATA w;
  WSAStartup(MAKEWORD(2, 2), &w);
#endif
  if (legacy) {
    g_enabled = true;
    std::thread(Worker, mode, peer).detach();
    return;
  }
  // Automatic: only if Steam is open and its DLL is next to the game.
#ifdef _WIN32
  if (!LoadLibraryA("steam_api64.dll")) { Log("auto: steam_api64.dll missing; online off"); return; }
#endif
  // Steam may be starting (Linux/Batocera): retry for a few seconds before giving up.
#ifdef _WIN32
  const int tries = 4;
#else
  const int tries = 40;
#endif
  bool ok = false;
  for (int i = 0; i < tries && !(ok = SteamAPI_Init()); ++i) std::this_thread::sleep_for(std::chrono::seconds(1));
  if (!ok) { Log("auto: Steam cerrado (SteamAPI_Init fallo); online apagado"); return; }
  g_my_id = SteamUser()->GetSteamID().ConvertToUint64();
  g_my_name = SteamFriends()->GetPersonaName();
  Log("auto: Steam OK: %s (%llu)", g_my_name.c_str(), (unsigned long long)g_my_id);
  g_server_ip = (127u << 24) | 1u;
  g_auto = true;
  g_enabled = true;
  std::thread(Worker, std::string("auto"), uint64_t(0)).detach();
  LaunchLocalBlaze();
}

}  // namespace

bool Enabled() {
  static std::once_flag once;
  std::call_once(once, Start);
  return g_enabled;
}

uint32_t ServerIp() { Enabled(); return g_server_ip; }
bool AutoLocal() { return Enabled() && g_auto; }
uint32_t VirtualIpNet() {
  if (!AutoLocal()) return 0;
  // Unique private IP per player (10.x.y.z) taken from their Steam account: two players that
  // have the same IP at home are not confused with each other.
  const uint32_t id = static_cast<uint32_t>(g_my_id & 0xFFFFFFFFu) * 2654435761u;
  const uint8_t b1 = uint8_t(id >> 16), b2 = uint8_t(id >> 8), b3 = uint8_t(1 + (id & 0xFF) % 253);
  return htonl((10u << 24) | (uint32_t(b1) << 16) | (uint32_t(b2) << 8) | b3);
}
std::string PersonaName() { return AutoLocal() ? g_my_name : std::string(); }
uint32_t MapFrom(uint32_t ip) {
  return (ip == kVirtualIp && Enabled() && g_server_ip) ? g_server_ip.load() : ip;
}

bool TrySend(uint32_t ip, uint16_t port, const uint8_t* data, uint32_t len) {
  if (!Enabled()) return false;
  // the game sends to the virtual IP or, as today, to the server relay (real IP :3659)
  const bool relay = g_server_ip && ip == g_server_ip && port == 3659;
  if (ip != kVirtualIp && !relay) return false;
  static std::atomic<int> logged{0};
  if (logged++ < 3) Log("send: %u.%u.%u.%u:%u (%u bytes) through Steam", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255, port, len);
  const uint64_t peer = g_peer;
  if (!peer || len == 0 || len > 60000) { g_dropped++; return true; }
  uint8_t buf[65536];
  buf[0] = static_cast<uint8_t>(port >> 8);
  buf[1] = static_cast<uint8_t>(port & 0xFF);
  std::memcpy(buf + 2, data, len);
  SteamNetworkingIdentity id;
  id.SetSteamID64(peer);
  const int flags = len + 2 <= 1100 ? k_nSteamNetworkingSend_UnreliableNoNagle : k_nSteamNetworkingSend_Reliable;
  SteamNetworkingMessages()->SendMessageToUser(id, buf, len + 2, flags, kChannel);
  g_sent++;
  return true;
}

}  // namespace rex::xam::online::steam
