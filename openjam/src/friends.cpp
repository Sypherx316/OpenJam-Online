// NBA JAM: On Fire Edition - in-game friends list for SERVER OPENJAM
//
// On the 360 the game does not draw its own friends list: it opens the system guide (XamShowFriendsUI /
// XamShowGameInviteUI). Here that "guide" is this window. It also opens with F8 and, in the main
// menu, with RB+X.
//
// Only acts if openjam_online.ini has server=; it also needs usuario= and clave=. A separate thread
// talks to POST /amigos (see accounts.py on the server) every few seconds.

#include "friends.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include "apt_trace.h"
#include "host.h"
#include "host_pad.h"
#include "lang.h"
#include "mod_picker.h"
#include "mod_swap.h"
#include "session_invite.h"
#include "voice.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ui/ui_system.h>

bool NbaMatchOnScreen();    // minimal/ultrawide.cpp
void NbaQuickMatchStart();  // minimal/menu_pointer_013.cpp
void NbaArenaJoinStart(const std::string& blob);
bool NbaQuickMatchBusy();
void NbaQuickMatchMatched();
bool NbaFrontEndOnMainMenu();  // src/apt_trace.cpp
int NbaFrontEndArena();  // src/apt_trace.cpp; 0 = not the Online Arena screen
bool NbaArenaScreenStill();
bool NbaArenaStillThere();  // same file; still true while that screen just sits there
void NbaQuickMatchStop();

// Really on the court. After a match the Road Trip map uses a 3D camera and NbaMatchOnScreen() stays
// on: in a room (the last session created is a room one) it does not count as a match.
static bool InMatch() {
  return NbaMatchOnScreen() && !NbaFrontEndOnMainMenu() && !(NbaSessionInLobby() && NbaArenaStillThere());
}

// Where plain X belongs to the friends window: main menu and Online Arena.
static bool XOpensFriends() {
  // Main menu only. Elsewhere X belongs to the game: where it offers to invite, it asks for the window.
  return NbaFrontEndOnMainMenu();
}

namespace {

// ---------------------------------------------------------------- Configuracion

struct Config {
  std::string server, user, password;
  int port = 36000;
};

std::string Trim(std::string s) {
  const char* ws = " \t\r\n\"'";
  const auto b = s.find_first_not_of(ws);
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

// The same file, and the same rules, that the engine reads (xam/online/online_config.cpp).
Config LoadConfig() {
  Config c;
  std::ifstream ini("openjam_online.ini");
  if (!ini) ini.open(NbaExeDir() / "openjam_online.ini");
  for (std::string line; std::getline(ini, line);) {
    const auto eq = line.find('=');
    if (eq == std::string::npos || line[0] == '#' || line[0] == ';') continue;
    const std::string k = Trim(line.substr(0, eq)), v = Trim(line.substr(eq + 1));
    if (k == "server") c.server = v;
    else if (k == "port") c.port = std::atoi(v.c_str());
    else if (k == "usuario") c.user = v;
    else if (k == "clave") c.password = v;
  }
  if (const char* e = std::getenv("OPENJAM_SERVER")) c.server = e;
  if (const auto colon = c.server.rfind(':'); colon != std::string::npos) {
    c.port = std::atoi(c.server.c_str() + colon + 1);
    c.server.resize(colon);
  }
  return c;
}

const Config& Cfg() {
  static const Config config = LoadConfig();
  return config;
}

// ---------------------------------------------------------------- Estado compartido

struct Friend {
  std::string name;
  bool online = false;
  std::string state;     // "", "sala" (room), "partida" (match) or "buscando" (searching) (4th field of A)
  bool in_room = false;  // is in a room you can join (5th field of A)
};

struct Member {
  std::string name;
  bool leader = false;
  bool online = false;
};

struct ChatLine {
  unsigned seq = 0;
  std::string name;  // "*" = system notice
  std::string text;
};

struct Snapshot {
  std::vector<Friend> friends;
  std::vector<std::string> requests, invites;
  std::map<std::string, std::string> editions;  // E: each friend's edition
  std::set<std::string> arena_invites;      // I, 3rd field "arena"
  bool road_room = false;                   // LM 0: your room is on Road Trip (co-op); else Online Arena
  std::map<std::string, unsigned> invite_n;  // IN: changes when somebody invites you again
  std::map<std::string, bool> waiting;       // W: guests of your arena; true = just accepted
  bool in_room = false;                    // Q
  std::string room_leader;
  bool room_private = false;               // Q, 4th field: join by invitation only
  bool room_access_known = false;          // old servers do not send it: no access row
  int room_id = 0;
  std::vector<Member> members;             // N
  std::vector<std::string> room_invites;   // QI
  std::vector<ChatLine> chat;              // C (accumulated, last 40)
  unsigned chat_seq = 0;                   // CS: ultimo visto
  std::vector<std::string> recent;  // played with you and are not friends
  std::vector<std::string> blocked;  // blocked by you (B)
  std::vector<std::string> rivals;   // other players in your current match (V)
  std::string mate;
  bool ready = false;     // both accepted
  bool loaded = false;    // a good reply has already arrived
  std::string problem;    // why there is no list
  std::string message;    // reply to the last action
  unsigned message_seq = 0;
};

struct Job {
  std::string action, who, text;
};

struct Shared {
  std::mutex lock;
  std::condition_variable wake;
  Snapshot snap;
  std::deque<Job> queue;
  std::string join;    // J: session to follow, taken once by the window
  std::deque<std::pair<std::string, std::string>> direct;  // D: private messages received (from, text)
  unsigned since = 0;  // last CS of the room: the server only sends later chat
};

// Never destroyed: the network thread is still alive when the program exits.
Shared& S() {
  static Shared* shared = new Shared;
  return *shared;
}

std::atomic<bool> g_want_open{false};  // the game asks for it (XamShow...UI)
std::atomic<bool> g_fast{false};       // Room tab open: poll more often (chat)

// "Base game", "1990s", "2020s", "Legends": what your friends see next to your name.
// Switching mods restarts the process, so looking once is enough.
std::string Edition() {
  std::vector<NbaMod> mods;
  size_t active = 0;
  if (!NbaModList(&mods, &active) || active >= mods.size()) return "Base game";
  std::string name = mods[active].name;
  const auto tail = name.find(" On Fire Edition");
  if (tail != std::string::npos) name.resize(tail);
  return name;
}

// Two different editions cannot play together (it hangs). The room and its chat are fine: only the match.
std::string g_edition_notice;  // under S().lock; the screen picks it up and shows it

// "Base game" is what the server and the other players receive; it is translated only on screen.
std::string EditionText(const std::string& edition) {
  return edition == "Base game" ? Tr("Base game", "Juego base") : edition;
}

bool Send(const std::string& action, const std::string& who, const std::string& text = std::string()) {
  {
    static const std::string mine = Edition();
    std::lock_guard<std::mutex> guard(S().lock);
    if (action == "invitar" || action == "aceptar") {
      const auto theirs = S().snap.editions.find(who);
      if (theirs != S().snap.editions.end() && theirs->second != mine) {
        g_edition_notice = who + Tr(" is on ", " usa ") + EditionText(theirs->second) +
                         Tr("\nYou are on ", "\nEste equipo usa ") + EditionText(mine);  // dos lineas
        REXLOG_INFO("friends: {} blocked, {} on {} and you on {}", action, who, theirs->second, mine);
        return false;
      }
    }
    if (S().queue.size() < 8) S().queue.push_back({action, who, text});
  }
  S().wake.notify_one();
  return true;
}

// ---------------------------------------------------------------- Red

#ifdef _WIN32
int Post(const std::string& body, std::string* out) {
  out->clear();
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  if (getaddrinfo(Cfg().server.c_str(), std::to_string(Cfg().port).c_str(), &hints, &res) != 0 || !res) {
    return 0;
  }
  const SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (s == INVALID_SOCKET) {
    freeaddrinfo(res);
    return 0;
  }
  const DWORD timeout = 5000;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
  const bool connected = connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) == 0;
  freeaddrinfo(res);
  if (!connected) {
    closesocket(s);
    return 0;
  }
  const std::string request = "POST /amigos HTTP/1.1\r\nHost: " + Cfg().server +
                              "\r\nConnection: close\r\nContent-Type: application/json\r\n"
                              "Content-Length: " +
                              std::to_string(body.size()) + "\r\n\r\n" + body;
  for (size_t sent = 0; sent < request.size();) {
    const int n = send(s, request.data() + sent, static_cast<int>(request.size() - sent), 0);
    if (n <= 0) {
      closesocket(s);
      return 0;
    }
    sent += static_cast<size_t>(n);
  }
  std::string raw;
  char buffer[4096];
  for (;;) {
    const int n = recv(s, buffer, sizeof(buffer), 0);
    if (n <= 0 || raw.size() > (1u << 18)) break;
    raw.append(buffer, static_cast<size_t>(n));
  }
  closesocket(s);
  if (raw.compare(0, 5, "HTTP/") != 0) return 0;
  const auto space = raw.find(' ');
  if (const auto end = raw.find("\r\n\r\n"); end != std::string::npos) *out = raw.substr(end + 4);
  return space == std::string::npos ? 0 : std::atoi(raw.c_str() + space + 1);
}
#else
int Post(const std::string& body, std::string* out) {
  out->clear();
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  if (getaddrinfo(Cfg().server.c_str(), std::to_string(Cfg().port).c_str(), &hints, &res) != 0 || !res) {
    return 0;
  }
  const int s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (s < 0) {
    freeaddrinfo(res);
    return 0;
  }
  timeval timeout{};
  timeout.tv_sec = 5;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  const bool connected = connect(s, res->ai_addr, res->ai_addrlen) == 0;
  freeaddrinfo(res);
  if (!connected) {
    close(s);
    return 0;
  }
  const std::string request = "POST /amigos HTTP/1.1\r\nHost: " + Cfg().server +
                              "\r\nConnection: close\r\nContent-Type: application/json\r\n"
                              "Content-Length: " +
                              std::to_string(body.size()) + "\r\n\r\n" + body;
  for (size_t sent = 0; sent < request.size();) {
    const ssize_t n = send(s, request.data() + sent, request.size() - sent, MSG_NOSIGNAL);
    if (n <= 0) {
      close(s);
      return 0;
    }
    sent += static_cast<size_t>(n);
  }
  std::string raw;
  char buffer[4096];
  for (;;) {
    const ssize_t n = recv(s, buffer, sizeof(buffer), 0);
    if (n <= 0 || raw.size() > (1u << 18)) break;
    raw.append(buffer, static_cast<size_t>(n));
  }
  close(s);
  if (raw.compare(0, 5, "HTTP/") != 0) return 0;
  const auto space = raw.find(' ');
  if (const auto end = raw.find("\r\n\r\n"); end != std::string::npos) *out = raw.substr(end + 4);
  return space == std::string::npos ? 0 : std::atoi(raw.c_str() + space + 1);
}
#endif

std::string Quote(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') out += '\\';
    out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
  }
  return out + "\"";
}

// Lineas "letra<TAB>campo<TAB>campo".
std::vector<std::vector<std::string>> Lines(const std::string& text) {
  std::vector<std::vector<std::string>> lines;
  std::vector<std::string> line(1);
  for (char c : text) {
    if (c == '\n') {
      lines.push_back(std::move(line));
      line.assign(1, {});
    } else if (c == '\t') {
      line.emplace_back();
    } else {
      line.back() += c;
    }
  }
  return lines;
}

void SetProblem(const std::string& problem) {
  std::lock_guard<std::mutex> guard(S().lock);
  S().snap.problem = problem;
  S().snap.loaded = false;
}

void Apply(const std::string& text) {
  std::lock_guard<std::mutex> guard(S().lock);
  Snapshot& old = S().snap;
  Snapshot fresh;
  fresh.loaded = true;
  fresh.message = old.message;
  fresh.message_seq = old.message_seq;
  std::vector<ChatLine> news;
  unsigned cs = 0;
  for (const auto& f : Lines(text)) {
    if (f.size() < 2) continue;
    if (f[0] == "A" && f.size() > 2) {
      Friend fr;
      fr.name = f[1];
      fr.online = f[2] == "1";
      if (f.size() > 3) fr.state = f[3];
      fr.in_room = f.size() > 4 && f[4] == "1";
      fresh.friends.push_back(std::move(fr));
    } else if (f[0] == "Q" && f.size() > 2) {
      fresh.in_room = true;
      fresh.room_leader = f[1];
      fresh.room_id = std::atoi(f[2].c_str());
      fresh.room_access_known = f.size() > 3;
      fresh.room_private = f.size() > 3 && f[3] == "1";
    } else if (f[0] == "N" && f.size() > 3) {
      Member m;
      m.name = f[1];
      m.leader = f[2] == "1";
      m.online = f[3] == "1";
      fresh.members.push_back(std::move(m));
    } else if (f[0] == "QI") {
      fresh.room_invites.push_back(f[1]);
    } else if (f[0] == "C" && f.size() > 3) {
      ChatLine c;
      c.seq = static_cast<unsigned>(std::strtoul(f[1].c_str(), nullptr, 10));
      c.name = f[2];
      c.text = f[3];
      news.push_back(std::move(c));
    } else if (f[0] == "CS") {
      cs = static_cast<unsigned>(std::strtoul(f[1].c_str(), nullptr, 10));
    } else if (f[0] == "B") {
      fresh.blocked.push_back(f[1]);
    } else if (f[0] == "E" && f.size() > 2) {
      fresh.editions[f[1]] = f[2];
    } else if (f[0] == "D" && f.size() > 2) {
      S().direct.emplace_back(f[1], f[2]);
    } else if (f[0] == "V") {
      fresh.rivals.push_back(f[1]);
    } else if (f[0] == "R") {
      fresh.recent.push_back(f[1]);
    } else if (f[0] == "S") {
      fresh.requests.push_back(f[1]);
    } else if (f[0] == "I") {
      fresh.invites.push_back(f[1]);
      if (f.size() > 2 && f[2] == "arena") fresh.arena_invites.insert(f[1]);
    } else if (f[0] == "LM" && f.size() > 1) {
      fresh.road_room = f[1] == "0";
    } else if (f[0] == "IN" && f.size() > 2) {
      fresh.invite_n[f[1]] = static_cast<unsigned>(std::strtoul(f[2].c_str(), nullptr, 10));
    } else if (f[0] == "W" && f.size() > 2) {
      fresh.waiting[f[1]] = f[2] == "1";
    } else if (f[0] == "J" && f.size() > 2 && f[1] == "arena") {
      S().join = f[2];
    } else if (f[0] == "P" && f.size() > 2) {
      fresh.mate = f[1];
      fresh.ready = f[2] == "1";
    } else if (f[0] == "M") {
      fresh.message = f[1];
      ++fresh.message_seq;
    }
  }
  // Chat: accumulates while you stay in the same room. If the room changed (or you just joined), what
  // arrived was requested with the previous room's "desde": drop it and ask again from zero.
  if (fresh.in_room && old.in_room && old.room_id == fresh.room_id) {
    fresh.chat = std::move(old.chat);
    for (auto& c : news) {
      if (c.seq > old.chat_seq) fresh.chat.push_back(std::move(c));
    }
    fresh.chat_seq = (std::max)(old.chat_seq, cs);
    if (fresh.chat.size() > 40) fresh.chat.erase(fresh.chat.begin(), fresh.chat.end() - 40);
    S().since = fresh.chat_seq;
  } else {
    S().since = 0;
    if (fresh.in_room) S().queue.push_back({"lista", "", ""});  // another round right away, no waiting
  }
  if (old.rivals.empty() && !fresh.rivals.empty()) NbaQuickMatchMatched();
  old = std::move(fresh);
}

void NetThread() {
#ifdef _WIN32
  WSADATA data;
  WSAStartup(MAKEWORD(2, 2), &data);
#endif
  using std::chrono::seconds;
  std::string token;
  std::chrono::milliseconds pause{0};
  const std::string edition = Edition();
  for (;;) {
    Job job{"lista", "", ""};
    unsigned since = 0;
    {
      std::unique_lock<std::mutex> guard(S().lock);
      S().wake.wait_for(guard, pause, [] { return !S().queue.empty(); });
      if (!S().queue.empty()) {
        job = S().queue.front();
        S().queue.pop_front();
      }
      since = S().since;
    }
    std::string text;
    if (token.empty()) {
      const int code = Post("{\"accion\":\"entrar\",\"usuario\":" + Quote(Cfg().user) +
                                ",\"clave\":" + Quote(Cfg().password) + ",\"lang\":" + Quote(Tr("en", "es")) + "}",
                            &text);
      for (const auto& f : Lines(text)) {
        if (code == 200 && f.size() > 1 && f[0] == "T") token = f[1];
      }
      if (token.empty()) {
        SetProblem(code == 0      ? Tr("Cannot reach SERVER OPENJAM.", "No se puede conectar con SERVER OPENJAM.")
                   : code == 401  ? Tr("Wrong user or password in openjam_online.ini.", "Usuario o clave incorrectos en openjam_online.ini.")
                   : code == 429  ? Tr("Too many attempts. Wait a few minutes.", "Demasiados intentos. Espera unos minutos.")
                                  : Tr("This server has no accounts.", "Este servidor no tiene cuentas."));
        // no hurry: a wrong password must not end up locking the account
        pause = seconds(code == 0 ? 10 : 60);
        continue;
      }
      REXLOG_INFO("friends: session opened as {}", Cfg().user);
    }
    const int code = Post("{\"accion\":" + Quote(job.action) + ",\"token\":" + Quote(token) +
                              ",\"quien\":" + Quote(job.who) + ",\"texto\":" + Quote(job.text) +
                              ",\"edicion\":" + Quote(edition) + ",\"desde\":" + std::to_string(since) + ",\"lang\":" + Quote(Tr("en", "es")) + "}",
                          &text);
    if (code == 200) {
      Apply(text);
      // so the invite arrives at once; with the Room tab open the chat feels alive
      pause = std::chrono::milliseconds(g_fast.load() ? 400 : 1000);
    } else {
      if (code == 401) token.clear();  // the server restarted: sign in again
      SetProblem(Tr("Cannot reach SERVER OPENJAM.", "No se puede conectar con SERVER OPENJAM."));
      pause = seconds(5);
    }
  }
}

// ---------------------------------------------------------------- Ventana

constexpr uint16_t kUp = 0x0001, kDown = 0x0002, kLeftPad = 0x0004, kRightPad = 0x0008, kBack = 0x0020, kRB = 0x0200, kStart = 0x0010, kA = 0x1000, kB = 0x2000, kX = 0x4000, kY = 0x8000, kLB = 0x0100;

// Mock-up colors: black with green (kBlue stayed as the light green of the labels).
const ImU32 kOrange = IM_COL32(224, 164, 58, 255);
const ImU32 kBlue = IM_COL32(127, 207, 147, 255);
const ImU32 kAccent = IM_COL32(95, 208, 122, 255);
const ImU32 kAccentText = IM_COL32(127, 207, 147, 255);
const ImU32 kPrimary = IM_COL32(47, 107, 64, 255);
const ImU32 kBad = IM_COL32(240, 149, 149, 255);
const ImU32 kPlate = IM_COL32(15, 15, 15, 250);
const ImU32 kDim = IM_COL32(0, 0, 0, 140);
const ImU32 kRowIdle = IM_COL32(28, 28, 28, 255);
const ImU32 kRowChosen = IM_COL32(30, 50, 37, 255);
const ImU32 kEdge = IM_COL32(68, 68, 68, 255);
const ImU32 kLine = IM_COL32(46, 46, 46, 255);
const ImU32 kFree = IM_COL32(96, 96, 96, 255);
const ImU32 kName = IM_COL32(232, 232, 232, 255);
const ImU32 kQuiet = IM_COL32(154, 154, 154, 255);
const ImU32 kOnline = IM_COL32(95, 208, 122, 255);

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Muted (on this machine only): one name per line in silenciados.txt next to the exe.
std::set<std::string>& Muted() {
  static std::set<std::string> muted = [] {
    std::set<std::string> names;
    std::ifstream in("silenciados.txt");
    if (!in) in.open(NbaExeDir() / "silenciados.txt");
    for (std::string line; std::getline(in, line);) {
      line = Trim(line);
      if (!line.empty()) names.insert(Lower(line));
    }
    return names;
  }();
  return muted;
}

bool IsMuted(const std::string& name) { return Muted().count(Lower(name)) != 0; }

void SaveMuted() {
  std::ofstream out(NbaExeDir() / "silenciados.txt", std::ios::trunc);
  for (const auto& n : Muted()) out << n << "\n";
}

std::string MutedMark(const std::string& name) { return IsMuted(name) ? " (muted)" : ""; }

bool IsMe(const std::string& name) { return Lower(name) == Lower(Cfg().user); }

// Panel tabs.
constexpr int kTabRoom = 0, kTabFriends = 1, kTabRecent = 2;

enum class Kind {
  kInvite, kRequest, kMate, kFriend, kRecent, kBlocked, kAdd,
  kRoomInvite, kMember, kChat, kAccess, kLeave
};

struct Row {
  Kind kind;
  std::string who;
  std::string label;
  std::string tag;
  ImU32 tag_color;
  bool online = false;   // friends: connected
  bool in_room = false;  // friends: has a room you can join
};

std::string FriendTag(const Friend& f) {
  if (!f.online) return "OFFLINE";
  if (f.state == "partida") return "IN MATCH";
  if (f.state == "buscando") return "SEARCHING";
  if (f.state == "sala" || f.in_room) return "IN ROOM";
  return "ONLINE";
}

std::string TagText(const std::string& tag) {
  static const std::pair<const char*, const char*> kTags[] = {
      {"OFFLINE", "DESCONECTADO"}, {"ONLINE", "EN LINEA"},  {"IN MATCH", "JUGANDO"},   {"SEARCHING", "BUSCANDO"},
      {"IN ROOM", "EN SALA"},      {"INVITE", "INVITACION"}, {"LEADER", "LIDER"},      {"PRIVATE", "PRIVADA"},
      {"PUBLIC", "PUBLICA"},       {"LEAVE", "SALIR"},      {"CHAT", "CHAT"},          {"ADD", "AGREGAR"},
      {"UNBLOCK", "DESBLOQUEAR"},  {"REQUEST", "SOLICITUD"}, {"READY", "LISTO"},      {"WAITING", "ESPERANDO"},
      {"KEYBOARD", "TECLADO"}};
  if (NbaSpanish()) {
    for (const auto& [en, es] : kTags) {
      if (tag == en) return es;
    }
  }
  return tag;
}

std::vector<Row> Rows(const Snapshot& s, int tab) {
  std::vector<Row> rows;
  if (!s.loaded) return rows;
  if (tab == kTabRoom) {
    for (const auto& n : s.room_invites) {
      rows.push_back({Kind::kRoomInvite, n, n + Tr(" invites you to their room", " te invita a su sala"), "INVITE", kOrange});
    }
    if (s.in_room) {
      for (const auto& m : s.members) {
        const std::string label = m.name + (IsMe(m.name) ? Tr(" (you)", " (tu)") : MutedMark(m.name));
        rows.push_back({Kind::kMember, m.name, label, m.leader ? "LEADER" : (m.online ? "ONLINE" : "OFFLINE"),
                        m.leader ? kOrange : (m.online ? kOnline : kQuiet)});
      }
      if (s.room_access_known) {
        // who = the action that flips it
        rows.push_back({Kind::kAccess, s.room_private ? "sala_publica" : "sala_privada", Tr("Room access", "Acceso a la sala"),
                        s.room_private ? "PRIVATE" : "PUBLIC", s.room_private ? kOrange : kOnline});
      }
      rows.push_back({Kind::kLeave, "", Tr("Leave the room", "Salir de la sala"), "LEAVE", kQuiet});
    }
    if (s.in_room) rows.push_back({Kind::kChat, "", Tr("Write a message", "Escribir un mensaje"), "CHAT", kBlue});
    return rows;
  }
  if (tab == kTabRecent) {
    for (const auto& n : s.recent) rows.push_back({Kind::kRecent, n, n + MutedMark(n) + Tr(" (played with you)", " (jugaron juntos)"), "ADD", kBlue});
    for (const auto& n : s.blocked) rows.push_back({Kind::kBlocked, n, n + Tr(" (blocked)", " (bloqueado)"), "UNBLOCK", kQuiet});
    return rows;
  }
  for (const auto& n : s.invites) {
    rows.push_back({Kind::kInvite, n, n + (s.arena_invites.count(n) ? Tr(" invites you to their game", " te invita a su partida")
                                                           : Tr(" invites you to play", " te invita a jugar")),
                    "INVITE", kOrange});
  }
  for (const auto& n : s.requests) rows.push_back({Kind::kRequest, n, n + Tr(" wants to be your friend", " quiere ser tu amigo"), "REQUEST", kBlue});
  if (!s.mate.empty()) {
    rows.push_back({Kind::kMate, s.mate, Tr("Match with ", "Partida con ") + s.mate, s.ready ? "READY" : "WAITING",
                    s.ready ? kOnline : kQuiet});
  }
  for (const auto& f : s.friends) {
    Row row{Kind::kFriend, f.name, f.name + MutedMark(f.name), FriendTag(f), f.online ? kOnline : kQuiet};
    row.online = f.online;
    row.in_room = f.in_room;
    rows.push_back(std::move(row));
  }
  rows.push_back({Kind::kAdd, "", Tr("Add a friend", "Agregar un amigo"), "KEYBOARD", kQuiet});
  return rows;
}

std::string Hint(const Row& row, bool leader) {
  switch (row.kind) {
    case Kind::kBlocked: return Tr("A / Enter: unblock", "A / Enter: desbloquear");
    case Kind::kInvite:
    case Kind::kRequest: return Tr("A / Enter: accept     X / Del: decline", "A / Enter: aceptar     X / Supr: rechazar");
    case Kind::kMate: return Tr("A / Enter: cancel the match", "A / Enter: cancelar la partida");
    case Kind::kFriend:
      return row.in_room ? Tr("A: invite to play   X: join room   Start: invite to room   RB / T: message", "A: invitar a jugar   X: entrar a su sala   Start: invitar a sala   RB / T: mensaje")
                         : Tr("A: invite to play   X / Start: invite to room   RB / T: message", "A: invitar a jugar   X / Start: invitar a sala   RB / T: mensaje");
    case Kind::kRecent: return Tr("A / Enter: send friend request", "A / Enter: enviar solicitud de amistad");
    case Kind::kAdd: return Tr("A / Enter: type their username", "A / Enter: escribir su usuario");
    case Kind::kRoomInvite: return Tr("A / Enter: accept     X / Del: decline", "A / Enter: aceptar     X / Supr: rechazar");
    case Kind::kMember: return leader && !IsMe(row.who) ? Tr("X / Del: kick from the room", "X / Supr: sacar de la sala") : "";
    case Kind::kChat: return Tr("A / Enter: write in the chat", "A / Enter: escribir en el chat");
    case Kind::kAccess:
      if (!leader) return Tr("Only the leader can change who can join", "Solo el lider puede cambiar quien entra");
      return row.who == "sala_privada" ? Tr("Public: friends can join     A / Enter: make it private", "Publica: entran tus amigos     A / Enter: hacerla privada")
                                       : Tr("Private: invitation only     A / Enter: make it public", "Privada: solo con invitacion     A / Enter: hacerla publica");
    case Kind::kLeave: return Tr("A / Enter: leave the room", "A / Enter: salir de la sala");
  }
  return "";
}

// Y to block / LB and M to mute: anyone who is not yourself.
bool CanBlock(const Row& row) {
  switch (row.kind) {
    case Kind::kFriend: case Kind::kRecent: case Kind::kRequest: case Kind::kInvite: case Kind::kMate:
    case Kind::kRoomInvite:
      return true;
    case Kind::kMember: return !IsMe(row.who);
    default: return false;
  }
}

bool CanMute(const Row& row) {
  switch (row.kind) {
    case Kind::kFriend: case Kind::kRecent: case Kind::kMate: return true;
    case Kind::kMember: return !IsMe(row.who);
    default: return false;
  }
}

// ---- On-screen keyboard (controller): 5 rows of 10. '#' = n-tilde, '~' = caps. ASCII and n-tilde only.
constexpr const char* kOskRows[5] = {"1234567890", "qwertyuiop", "asdfghjkl#", "zxcvbnm.,?", "~!-_:'()/+"};
const char* kEnye = "\xC3\xB1";
const char* kEnyeCap = "\xC3\x91";

std::string OskKey(int r, int c, bool caps) {
  const char ch = kOskRows[r][c];
  if (ch == '#') return caps ? kEnyeCap : kEnye;
  if (ch == '~') return "Aa";
  if (std::isalpha(static_cast<unsigned char>(ch))) return std::string(1, caps ? char(std::toupper(ch)) : ch);
  return std::string(1, ch);
}

// Last n bytes of s without cutting a UTF-8 character.
std::string Tail(const std::string& s, size_t n) {
  if (s.size() <= n) return s;
  size_t from = s.size() - n;
  while (from < s.size() && (static_cast<unsigned char>(s[from]) & 0xC0) == 0x80) ++from;
  return s.substr(from);
}

// Splits the text into lines of at most n bytes, cutting at spaces when possible.
std::vector<std::string> Wrap(const std::string& text, size_t n) {
  std::vector<std::string> out;
  std::string rest = text;
  while (rest.size() > n) {
    size_t cut = rest.rfind(' ', n);
    if (cut == std::string::npos || cut == 0) {
      cut = n;
      while (cut > 0 && (static_cast<unsigned char>(rest[cut]) & 0xC0) == 0x80) --cut;
    }
    out.push_back(rest.substr(0, cut));
    const size_t next = rest.find_first_not_of(' ', cut);
    rest.erase(0, next == std::string::npos ? rest.size() : next);
  }
  if (!rest.empty() || out.empty()) out.push_back(rest);
  return out;
}

class Friends : public rex::ui::DialogBase {
 public:
  Friends() : pads_(NbaPathFromUtf8(rex::cvar::Query<std::string>("hid_mappings_file"))) {}

  ~Friends() override { NbaVoiceShutdown(); }

  // Keeps holding the controller until it is released, so the B that closes does not reach the menu.
  bool WantsExclusiveInput() const override { return open_ || draining_ || !asking_.empty(); }

  bool Draw(ImGuiIO& io) override {
    const bool keep = DrawScreens(io);
    Warning(io);
    return keep;
  }

  // Large notice in the center, on two lines, with the game's font.
  void Warning(ImGuiIO& io) {
    if (ImGui::GetTime() >= warning_until_) return;
    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* font = NbaDisplayFont();
    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, kDim);
    const auto split = warning_.find('\n');
    std::string lines[2] = {warning_.substr(0, split),
                            split == std::string::npos ? std::string() : warning_.substr(split + 1)};
    float sizes[2], widest = 0.0f;
    for (int i = 0; i < 2; ++i) {
      for (char& c : lines[i]) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      sizes[i] = 52.0f;  // only shrinks if the name is very long
      float width = font->CalcTextSizeA(sizes[i], FLT_MAX, 0.0f, lines[i].c_str()).x;
      if (width > 900.0f) sizes[i] *= 900.0f / width, width = 900.0f;
      widest = (std::max)(widest, width);
    }
    const float half = widest * 0.5f + 48.0f;  // the window fits the text, with a margin on each side
    dl->AddRectFilled(fit.at(640 - half, 260), fit.at(640 + half, 460), kPlate, 12.0f * fit.s);
    dl->AddRect(fit.at(640 - half, 260), fit.at(640 + half, 460), kAccent, 12.0f * fit.s, 0, 4.0f * fit.s);
    for (int i = 0; i < 2; ++i) {
      Text(dl, fit, font, sizes[i], 640, 292.0f + 80.0f * i, i ? kOrange : kName, lines[i], 1);
    }
  }

  bool DrawScreens(ImGuiIO& io) {
    if (Cfg().server.empty()) return true;  // no online: as if it did not exist
    Snapshot snap;
    {
      std::lock_guard<std::mutex> guard(S().lock);
      snap = S().snap;
      for (const auto& [from, text] : S().direct) {  // private message: notice on top and under their name
        last_direct_[from] = text;
        toast_ = from + ": " + text, toast_until_ = ImGui::GetTime() + 10.0;
      }
      S().direct.clear();
      if (!g_edition_notice.empty()) {  // also as a notice, with the window closed
        warning_ = std::move(g_edition_notice), warning_until_ = ImGui::GetTime() + 5.0;
        g_edition_notice.clear();
      }
    }
    {  // you do not hear whom you muted; "" covers a rival whose game sends no names
      std::vector<std::string> muted(Muted().begin(), Muted().end());
      for (const auto& n : snap.rivals) {
        if (IsMuted(n)) {
          muted.push_back("");
          break;
        }
      }
      NbaVoiceMuted(muted);
    }
    NbaVoiceDraw(io, Cfg().server, Cfg().user, snap.in_room ? snap.room_id : 0);
    // "Loaded" = the main menu has already been reached. Before that nothing opens over the game.
    if (NbaFrontEndOnMainMenu()) loaded_ = true;
    if (g_want_open.exchange(false)) {
      Request();
      from_game_ = open_;  // the game itself asked to invite or to pick a friend (Road Trip)
    }
    in_room_ = snap.in_room;
    leader_ = snap.in_room && IsMe(snap.room_leader);
    if (snap.room_id != room_seen_) {  // you joined a room (or were removed): go to the Room tab
      if (snap.room_id != 0 && open_) tab_ = kTabRoom, chosen_ = 0, typing_ = false;
      room_seen_ = snap.room_id;
    }
    if (typing_ && chat_target_ && dm_to_.empty() && !in_room_) typing_ = false;  // removed from the room while typing
    g_fast.store(open_ && (tab_ == kTabRoom || in_room_));
    const std::vector<Row> rows = Rows(snap, tab_);
    chosen_ = rows.empty() ? 0 : std::clamp(chosen_, 0, int(rows.size()) - 1);
    arena_invites_ = snap.arena_invites;
    road_room_ = snap.road_room;
    Enter(snap);
    Follow();
    Watch(snap);
    Pad(rows);
    if (asking_.empty()) Keyboard(rows);
    Notice(io, snap);
    Waiting(io, snap);
    if (open_) Paint(io, snap, rows);
    if (!asking_.empty()) Question(io);
    Cover(io, snap);
    return true;  // never removed
  }

 private:
  // The invite is only announced (Notice). The question is opened by the player (RB+X or F8), and only with
  // the game loaded and in Online Arena.
  void Watch(const Snapshot& snap) {
    if (!snap.loaded) return;
    const auto has = [](const std::vector<std::string>& list, const std::string& n) {
      return std::find(list.begin(), list.end(), n) != list.end();
    };
    for (auto it = answered_.begin(); it != answered_.end();) it = has(snap.invites, *it) ? std::next(it) : answered_.erase(it);
    for (auto it = answered_room_.begin(); it != answered_room_.end();) {
      it = has(snap.room_invites, *it) ? std::next(it) : answered_room_.erase(it);
    }
    for (const auto& [n, number] : snap.invite_n) {  // invited again: ask again
      if (invite_numbers_[n] != number) invite_numbers_[n] = number, answered_.erase(n);
    }
    pending_.clear();
    for (const auto& n : snap.invites) {
      if (answered_.count(n)) continue;
      pending_ = n;
      break;
    }
    pending_room_.clear();
    for (const auto& n : snap.room_invites) {
      if (answered_room_.count(n)) continue;
      pending_room_ = n;
      break;
    }
    if (!asking_.empty() && (InMatch() || !has(asking_room_ ? snap.room_invites : snap.invites, asking_))) {
      asking_.clear();  // it was withdrawn or there is no longer anything to ask
      draining_ = true;
    }
  }

  bool CanAnswer() const {
    return loaded_ && NbaFrontEndArena() && !InMatch() && !NbaQuickMatchBusy();
  }

  // The room can be answered on any screen except on the court or while searching for a match.
  bool CanAnswerRoom() const { return loaded_ && !InMatch() && !NbaQuickMatchBusy(); }

  // RB+X, F8 or the game ask for the guide: the question if there is an invite and it can be answered;
  // otherwise the friends window.
  void Request() {
    if (!loaded_ || !asking_.empty()) return;
    // accepting takes you to the match by itself, so an invitation can be answered from any menu
    if (!pending_.empty() && CanAnswerRoom()) {
      asking_room_ = false;
      asking_ = pending_;
      yes_ = true;
      asked_at_ = ImGui::GetTime();
      REXLOG_INFO("friends: opening the invite from {}", asking_);
      return;
    }
    if (!pending_room_.empty() && CanAnswerRoom()) {
      asking_room_ = true;
      asking_ = pending_room_;
      yes_ = true;
      asked_at_ = ImGui::GetTime();
      REXLOG_INFO("friends: opening the room invite from {}", asking_);
      return;
    }
    Open();
  }

  void Answer(bool yes) { REXLOG_INFO("friends: answer {} to {}", yes, asking_);
    if (asking_room_) {
      Send(yes ? "sala_aceptar" : "sala_rechazar", asking_);
      answered_room_.insert(asking_);
    } else {
      Send(yes ? "aceptar" : "ignorar", asking_);
      answered_.insert(asking_);
    }
    asking_.clear();
    draining_ = true;
  }

  // Half a second ignored: an A already on its way to the menu does not accept by accident.
  bool Armed() const { return ImGui::GetTime() - asked_at_ > 0.5; }

  void Question(ImGuiIO& io) {
    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float s = fit.s;
    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, kDim);
    dl->AddRectFilled(fit.at(370, 230), fit.at(910, 490), kPlate, 10.0f * s);
    dl->AddRect(fit.at(370, 230), fit.at(910, 490), kAccent, 10.0f * s, 0, 3.0f * s);
    Text(dl, fit, NbaDisplayFont(), 15, 640, 256, kQuiet, "SERVER OPENJAM", 1);
    Text(dl, fit, NbaDisplayFont(), 26, 640, 298, kName,
         asking_room_                   ? asking_ + Tr(" invites you to their room", " te invita a su sala")
         : arena_invites_.count(asking_) ? asking_ + Tr(" invites you to their game", " te invita a su partida")
                                         : asking_ + Tr(" is inviting you", " te esta invitando"),
         1);
    Text(dl, fit, NbaTextFont(), 16, 640, 338, kQuiet, asking_room_ || arena_invites_.count(asking_) ? Tr("Do you want to join?", "¿Quieres entrar?")
                                                        : Tr("Do you want to play?", "¿Quieres jugar?"), 1);
    const auto button = [&](float left, const char* label, bool value) {
      const ImVec2 a = fit.at(left, 380), b = fit.at(left + 200, 434);
      const bool over = io.MousePos.x >= a.x && io.MousePos.x < b.x && io.MousePos.y >= a.y && io.MousePos.y < b.y;
      if (over && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) yes_ = value;
      const bool here = yes_ == value;
      dl->AddRectFilled(a, b, here ? kRowChosen : kRowIdle, 4.0f * s);
      dl->AddRect(a, b, here ? kAccent : kEdge, 4.0f * s, 0, (here ? 3.0f : 1.0f) * s);
      Text(dl, fit, NbaDisplayFont(), 22, left + 100, 395, kName, label, 1);
      return over && ImGui::IsMouseClicked(0);
    };
    const bool clicked_yes = button(420, Tr("Accept", "Aceptar"), true);
    const bool clicked_no = button(660, Tr("Decline", "Rechazar"), false);
    Text(dl, fit, NbaTextFont(), 14, 640, 456, kQuiet, Tr("A / Enter: choose     B / Esc: decline", "A / Enter: elegir     B / Esc: rechazar"), 1);
    const auto hit = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
    if (hit(ImGuiKey_LeftArrow)) yes_ = true;
    if (hit(ImGuiKey_RightArrow)) yes_ = false;
    if (!Armed()) return;
    if (clicked_yes) return Answer(true);
    if (clicked_no) return Answer(false);
    if (hit(ImGuiKey_Enter) || hit(ImGuiKey_KeypadEnter)) return Answer(yes_);
    if (hit(ImGuiKey_Escape)) return Answer(false);
  }

  // The invitation to an arena was accepted: go there and let the game join the host.
  void Follow() {
    std::string join;
    {
      std::lock_guard<std::mutex> guard(S().lock);
      join.swap(S().join);
    }
    if (join.empty()) return;  // the player accepted it: never dropped
    if (open_) Shut(), draining_ = true;
    covering_ = false;
    NbaSessionInviteSet(join);
  }

  // The host of an arena invitation stays in its room: say so, and withdraw it if the host leaves.
  void Waiting(ImGuiIO& io, const Snapshot& snap) {
    if (!snap.loaded) return;
    const std::string* name = nullptr;
    bool accepted = false, unanswered = false;
    for (const auto& [n, yes] : snap.waiting) {
      if (!name || (yes && !accepted)) name = &n, accepted = yes;
      unanswered = unanswered || !yes;
    }
    const bool there = NbaArenaStillThere();
    if (!unanswered || there) {
      left_sent_ = false;
    } else if (!left_sent_ && NbaFrontEndOnMainMenu() && !InMatch()) {
      Send("arena_fuera", "");
      left_sent_ = true;
    }
    if (!name || !there || open_ || !asking_.empty() || InMatch()) return;
    const std::string line = accepted ? *name + Tr(" accepted: joining...", " acepto: entrando...")
                                      : Tr("Waiting for ", "Esperando a ") + *name +
                                            Tr(" in your arena - stay here, don't start a search",
                                               " en tu arena - quedate aqui, no busques partida");
    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(fit.at(300, 84), fit.at(980, 116), kPlate, 6.0f * fit.s);
    dl->AddRect(fit.at(300, 84), fit.at(980, 116), kAccent, 6.0f * fit.s, 0, 2.0f * fit.s);
    Text(dl, fit, NbaTextFont(), 15, 640, 92, kName, line, 1);
  }

  // Each new entry counts its 12 s from zero.
  void Go() {
    covering_ = false;
    NbaQuickMatchStart();
  }

  // When both are ready (one invited and the other accepted), both go in on their own.
  void Enter(const Snapshot& snap) {
    if (!snap.loaded) return;
    if (known_ && snap.ready && !was_ready_) {
      if (open_) Shut(), draining_ = true;
      Go();
      paired_at_ = ImGui::GetTime();
    }
    // Accepted but back in the main menu without having played: the pair stayed open, it closes itself.
    // (If the match did start, the server already removed it.)
    if (!snap.ready) paired_at_ = 0.0;
    // Also outside the main menu (e.g. inside a room, where no search happens): after 30 s, always.
    const double waited = paired_at_ > 0.0 ? ImGui::GetTime() - paired_at_ : 0.0;
    if (waited > 30.0 || (waited > 20.0 && !NbaQuickMatchBusy() && !InMatch())) {
      paired_at_ = 0.0;
      NbaQuickMatchStop();
      Send("cancelar", snap.mate);
    }
    known_ = true;
    was_ready_ = snap.ready;
  }

  // Covers the way to the search: you see a single screen and not the cursor walking through menus.
  // If something gets stuck, after 12 s it is uncovered so you can see where it stopped.
  void Cover(ImGuiIO& io, const Snapshot& snap) {
    const double now = ImGui::GetTime();
    if (NbaQuickMatchBusy()) {
      if (!covering_) covering_ = true, cover_since_ = now;
      cover_until_ = now + 0.3;  // do not let the last screen change show
    }
    if (now >= cover_until_) covering_ = false;
    if (!covering_ || now - cover_since_ > 12.0 || open_ || !asking_.empty()) return;
    // The player's B or Esc also reach the game; here we only stop pressing for them.
    if (now - cover_since_ > 0.5 && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || (last_ & kB))) {
      NbaQuickMatchStop();
      covering_ = false;
      cover_until_ = 0.0;
      return;
    }
    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(15, 15, 15, 255));
    Text(dl, fit, NbaDisplayFont(), 18, 640, 280, kAccentText, "SERVER OPENJAM", 1);
    Text(dl, fit, NbaDisplayFont(), 32, 640, 322, kName,
         snap.mate.empty() ? std::string(Tr("Joining the match", "Entrando a la partida"))
                            : Tr("Joining the match with ", "Entrando a la partida con ") + snap.mate, 1);
    const int dots = int(now * 4.0) % 4;
    for (int i = 0; i < 3; ++i) {
      dl->AddCircleFilled(fit.at(616.0f + float(i) * 24.0f, 392), 6.0f * fit.s, i < dots ? kAccent : kRowIdle);
    }
    Text(dl, fit, NbaTextFont(), 14, 640, 660, kQuiet, Tr("B / Esc: cancel", "B / Esc: cancelar"), 1);
  }

  void Open() {
    open_ = true;
    typing_ = false;
    chosen_ = 0;
    tab_ = (in_room_ || !pending_room_.empty()) ? kTabRoom : kTabFriends;
    if (!Cfg().user.empty()) Send("lista", "");
  }

  void SetTab(int tab) {
    if (tab_ == tab) return;
    tab_ = tab;
    chosen_ = 0;
    typing_ = false;
    confirm_.clear();
  }

  void Shut() {
    open_ = false;
    from_game_ = false;
    typing_ = false;
  }

  void Move(int by, const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const int n = int(rows.size());
    chosen_ = (chosen_ + by + n) % n;
  }

  void Accept(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    switch (row.kind) {
      case Kind::kInvite:
        REXLOG_INFO("friends: accepting the invite from {}", row.who);
        Send("aceptar", row.who);
        break;
      case Kind::kRequest: Send("confirmar", row.who); break;
      case Kind::kMate: Send("cancelar", row.who); break;
      case Kind::kFriend: {
        // Road Trip is co-op: a private invitation to your room, the friend joins as your partner.
        // Online Arena (and the main menu) is versus: the quick match pairs you as rivals.
        const std::string host = road_room_ && (from_game_ || NbaArenaStillThere()) ? NbaSessionInviteHost()
                                                                                    : std::string();
        REXLOG_INFO("invite: road {} from_game {} room {} match {} online {} session {}", road_room_, from_game_, NbaArenaStillThere(),
                    InMatch(), row.online, !host.empty());
        if (!host.empty()) {
          REXLOG_INFO("road invite: sending the game session to {}", row.who);
          if (!Send("invitar", row.who, "arena:" + host)) break;
          Shut();
          draining_ = true;
          toast_ = Tr("You invited ", "Invitaste a ") + row.who + Tr(" to your game: stay here", " a tu partida: quedate aqui");
          toast_until_ = ImGui::GetTime() + 8.0;
          break;
        }
        // The host starts searching at once (also from Online Arena) and only the friend can match it.
        if (!Send("invitar", row.who)) break;
        if (row.online && !InMatch()) {
          Shut();
          draining_ = true;
          Go();
          toast_ = Tr("You invited ", "Invitaste a ") + row.who + Tr(": searching for a match", ": buscando partida");
          toast_until_ = ImGui::GetTime() + 8.0;
        }
        break;
      }
      case Kind::kRecent: Send("buscar", row.who); break;
      case Kind::kBlocked: Send("desbloquear", row.who); break;
      case Kind::kAdd:
        StartTyping(false);
        break;
      case Kind::kRoomInvite: Send("sala_aceptar", row.who); break;
      case Kind::kMember: break;
      case Kind::kChat: StartTyping(true); break;
      case Kind::kAccess:
        if (leader_) Send(row.who, "");
        break;
      case Kind::kLeave: Send("sala_salir", ""); break;
    }
  }

  void StartTyping(bool chat) {
    typing_ = true;
    chat_target_ = chat;
    dm_to_.clear();
    typed_.clear();
    osk_r_ = 1, osk_c_ = 0;
  }

  // Second press of the same key on the same item, within 4 s: confirms (kick).
  bool Confirm(const std::string& what) {
    const double now = ImGui::GetTime();
    if (confirm_ != what || now > confirm_until_) {
      confirm_ = what;
      confirm_until_ = now + 4.0;
      return false;
    }
    confirm_.clear();
    return true;
  }

  // RB / T: private message to the selected friend.
  void DirectMessage(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (row.kind != Kind::kFriend || !row.online) return;
    StartTyping(true);
    dm_to_ = row.who;
  }

  // Start / I: invite to the room (if there is none, the server creates it with you as leader).
  void RoomInvite(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (row.kind == Kind::kFriend) Send("sala_invitar", row.who);
  }

  // Y: block (asked twice); LB / M: mute or unmute the rival.
  void BlockKey(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (!CanBlock(row)) return;
    const double now = ImGui::GetTime();
    if (block_ask_ != row.who || now > block_until_) {
      block_ask_ = row.who;
      block_until_ = now + 4.0;
      return;
    }
    Send("bloquear", row.who);
    block_ask_.clear();
  }

  void MuteKey(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (!CanMute(row)) return;
    const std::string key = Lower(row.who);
    if (!Muted().erase(key)) Muted().insert(key);
    SaveMuted();
  }

  // X / Del: decline; on a friend, join their room (if any) or invite them to yours; on a member,
  // kick them (leader only, and asked twice).
  void Reject(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (row.kind == Kind::kInvite) Send("ignorar", row.who);
    if (row.kind == Kind::kRequest) Send("rechazar", row.who);
    if (row.kind == Kind::kRoomInvite) Send("sala_rechazar", row.who);
    if (row.kind == Kind::kFriend) Send(row.in_room ? "sala_unirse" : "sala_invitar", row.who);
    if (row.kind == Kind::kMember && leader_ && !IsMe(row.who) && Confirm("k" + row.who)) {
      Send("sala_expulsar", row.who);
    }
  }

  void Pad(const std::vector<Row>& rows) {
    NbaHostPadState state;
    const bool connected = pads_.Poll(state, WantsExclusiveInput());
    const uint16_t buttons = connected ? state.buttons : 0;
    const bool shoulder = (buttons & kRB) != 0;
    const uint16_t pressed = uint16_t(buttons & ~last_);
    last_ = buttons;
    const bool combo = shoulder && (buttons & kX) != 0;
    const bool combo_now = combo && !last_combo_;
    last_combo_ = combo;
    if (draining_ && !buttons && !ImGui::IsKeyDown(ImGuiKey_Enter) && !ImGui::IsKeyDown(ImGuiKey_Escape) &&
        !ImGui::IsMouseDown(0)) {
      draining_ = false;
    }
    if (!asking_.empty()) {
      if (pressed & (kUp | kLeftPad)) yes_ = true;
      if (pressed & (kDown | kRightPad)) yes_ = false;
      if (Armed() && (pressed & kA)) Answer(yes_);
      else if (Armed() && (pressed & kB)) Answer(false);
      return;
    }

    if (combo_now) {
      REXLOG_INFO("friends combo: open {} menu {} room {} court {} lobby {} busy {} invite '{}'", open_,
                  NbaFrontEndOnMainMenu(), NbaArenaStillThere(), NbaMatchOnScreen(), NbaSessionInLobby(),
                  NbaQuickMatchBusy(), pending_);
      if (open_) {
        Shut();
        draining_ = true;
      } else if (NbaFrontEndOnMainMenu() || (NbaArenaStillThere() && !InMatch()) || (!pending_.empty() && CanAnswerRoom()) ||
                 (!pending_room_.empty() && CanAnswerRoom())) {
        Request();
      }
      return;
    }
    // Plain X (the 360 friends button) opens the window in the main menu and in Online Arena; there the
    // game does not receive that X (NbaFriendsPadFilter). On other screens X belongs to the game: use RB+X or F8.
    if (!open_ && !draining_ && (pressed & kX) && !shoulder && XOpensFriends()) {
      REXLOG_INFO("friends: opened by plain X on the main menu");
      Request();
      return;
    }
    if (!open_) return;
    if (pressed & (kB | kBack)) {
      if (typing_) {
        typing_ = false;
      } else {
        Shut();
        draining_ = true;
      }
      return;
    }
    if (typing_) {
      OskPad(pressed);
      return;
    }
    if (pressed & kLeftPad) SetTab((tab_ + 2) % 3);
    if (pressed & kRightPad) SetTab((tab_ + 1) % 3);
    if (pressed & kUp) Move(-1, rows);
    if (pressed & kDown) Move(1, rows);
    if (pressed & kA) Accept(rows);
    if (pressed & kX) Reject(rows);
    if (pressed & kY) BlockKey(rows);
    if (pressed & kLB) MuteKey(rows);
    if (pressed & kStart) RoomInvite(rows);
    if (pressed & kRB) DirectMessage(rows);
  }

  // On-screen keyboard: D-pad moves, A types the key, X deletes, Y space, Start sends, B goes back.
  void OskPad(uint16_t pressed) {
    if (pressed & kUp) osk_r_ = (osk_r_ + 4) % 5;
    if (pressed & kDown) osk_r_ = (osk_r_ + 1) % 5;
    if (pressed & kLeftPad) osk_c_ = (osk_c_ + 9) % 10;
    if (pressed & kRightPad) osk_c_ = (osk_c_ + 1) % 10;
    if (pressed & kA) OskPress(osk_r_, osk_c_);
    if (pressed & kX) Backspace();
    if (pressed & kY) AddText(" ");
    if (pressed & kStart) Submit();
  }

  void OskPress(int r, int c) {
    if (kOskRows[r][c] == '~') {
      caps_ = !caps_;
      return;
    }
    AddText(OskKey(r, c, caps_));
  }

  // One character (visible ASCII or n-tilde). The user name only takes letters, numbers and _.
  void AddText(const std::string& s) {
    if (s.empty()) return;
    if (!chat_target_) {
      if (s.size() != 1 || !(std::isalnum(static_cast<unsigned char>(s[0])) || s[0] == '_')) return;
      if (typed_.size() < 15) typed_ += s;
      return;
    }
    const bool enye = s == kEnye || s == kEnyeCap;
    if (!enye && (s.size() != 1 || s[0] < 32 || s[0] > 126)) return;
    if (s == " " && (typed_.empty() || typed_.back() == ' ')) return;  // no double or leading spaces
    if (typed_.size() + s.size() <= 120) typed_ += s;
  }

  void Backspace() {
    while (!typed_.empty() && (static_cast<unsigned char>(typed_.back()) & 0xC0) == 0x80) typed_.pop_back();
    if (!typed_.empty()) typed_.pop_back();
  }

  void Submit() {
    if (!dm_to_.empty()) {
      if (typed_.find_first_not_of(' ') == std::string::npos) return;
      Send("mensaje", dm_to_, typed_);
      typed_.clear();
      typing_ = false;
    } else if (chat_target_) {
      if (!in_room_ || typed_.find_first_not_of(' ') == std::string::npos) return;
      Send("sala_chat", "", typed_);
      typed_.clear();  // the keyboard stays open to keep chatting
    } else if (typed_.size() >= 3) {
      Send("buscar", typed_);
      typing_ = false;
    }
  }

  void Keyboard(const std::vector<Row>& rows) {
    const auto hit = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
    if (hit(ImGuiKey_F8)) {
      open_ ? Shut() : Request();
      return;
    }
    if (!open_) return;
    const bool enter = hit(ImGuiKey_Enter) || hit(ImGuiKey_KeypadEnter);
    if (typing_) {
      // Keys are read directly, without relying on text input: letters, numbers, space and ASCII signs.
      // (N-tilde only comes from the on-screen keyboard.) In the user name, "-" types "_".
      const bool shift = ImGui::GetIO().KeyShift;
      for (int i = 0; i < 26; ++i) {
        if (hit(ImGuiKey(ImGuiKey_A + i))) AddText(std::string(1, char((chat_target_ && shift ? 'A' : 'a') + i)));
      }
      for (int i = 0; i < 10; ++i) {
        const bool pad_key = hit(ImGuiKey(ImGuiKey_Keypad0 + i));
        if (hit(ImGuiKey(ImGuiKey_0 + i)) || pad_key) {
          AddText(std::string(1, (shift && chat_target_ && !pad_key) ? ")!@#$%^&*("[i] : char('0' + i)));
        }
      }
      if (hit(ImGuiKey_Minus)) AddText(std::string(1, (!chat_target_ || shift) ? '_' : '-'));
      if (chat_target_) {
        if (hit(ImGuiKey_Space)) AddText(" ");
        if (hit(ImGuiKey_Period)) AddText(".");
        if (hit(ImGuiKey_Comma)) AddText(",");
        if (hit(ImGuiKey_Slash)) AddText(shift ? "?" : "/");
        if (hit(ImGuiKey_Semicolon)) AddText(shift ? ":" : ";");
        if (hit(ImGuiKey_Apostrophe)) AddText(shift ? "\"" : "'");
        if (hit(ImGuiKey_Equal)) AddText(shift ? "+" : "=");
      }
      if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) Backspace();
      if (hit(ImGuiKey_Escape)) typing_ = false;
      if (enter) Submit();
      return;
    }
    if (hit(ImGuiKey_Escape)) Shut();
    if (hit(ImGuiKey_LeftArrow)) SetTab((tab_ + 2) % 3);
    if (hit(ImGuiKey_RightArrow) || hit(ImGuiKey_Tab)) SetTab((tab_ + 1) % 3);
    if (hit(ImGuiKey_UpArrow)) Move(-1, rows);
    if (hit(ImGuiKey_DownArrow)) Move(1, rows);
    if (hit(ImGuiKey_Delete)) Reject(rows);
    if (hit(ImGuiKey_Y)) BlockKey(rows);
    if (hit(ImGuiKey_M)) MuteKey(rows);
    if (hit(ImGuiKey_I)) RoomInvite(rows);
    if (hit(ImGuiKey_T)) DirectMessage(rows);
    if (enter) Accept(rows);
  }

  // The game's 1280x720 stage, fitted to the window.
  struct Fit {
    float s, x, y;
    ImVec2 at(float sx, float sy) const { return ImVec2(x + sx * s, y + sy * s); }
  };
  static Fit StageFit(const ImVec2& display) {
    const float s = (std::min)(display.x / 1280.0f, display.y / 720.0f);
    return {s, (display.x - 1280.0f * s) * 0.5f, (display.y - 720.0f * s) * 0.5f};
  }

  static void Text(ImDrawList* dl, const Fit& fit, ImFont* font, float size, float x, float y, ImU32 color,
                   const std::string& text, int align = 0) {
    if (align) {
      const float w = font->CalcTextSizeA(size * fit.s, FLT_MAX, 0.0f, text.c_str()).x / fit.s;
      x -= align == 2 ? w : w * 0.5f;
    }
    dl->AddText(font, size * fit.s, fit.at(x, y), color, text.c_str());
  }

  // Short notice when an invite or request arrives and the window is closed.
  void Notice(ImGuiIO& io, const Snapshot& snap) {
    const double now = ImGui::GetTime();
    if (snap.loaded) {
      std::set<std::string> present;
      for (const auto& n : snap.invites) {
        const auto number = snap.invite_n.find(n);
        const std::string key = "I" + n + "#" + std::to_string(number == snap.invite_n.end() ? 0u : number->second);
        present.insert(key);
        if (!seen_.count(key)) {
          toast_ = Tr("You have an invitation from ", "Tienes una invitacion de ") + n, toast_until_ = now + 10.0;
          REXLOG_INFO("friends: invite notice from {}", n);
        }
      }
      for (const auto& n : snap.room_invites) {
        present.insert("Q" + n);
        if (!seen_.count("Q" + n)) toast_ = Tr("You have an invitation to the room of ", "Tienes una invitacion a la sala de ") + n, toast_until_ = now + 10.0;
      }
      for (const auto& n : snap.requests) {
        present.insert("S" + n);
        if (!seen_.count("S" + n)) toast_ = n + Tr(" wants to be your friend", " quiere ser tu amigo"), toast_until_ = now + 10.0;
      }
      if (snap.ready) {
        present.insert("P" + snap.mate);
        if (!seen_.count("P" + snap.mate)) {
          toast_ = Tr("Match with ", "Partida con ") + snap.mate + Tr(": joining quick match", ": entrando a partida rapida"), toast_until_ = now + 10.0;
        }
      }
      seen_ = std::move(present);
    }
    if (open_ || !asking_.empty()) toast_until_ = 0.0;   // already looking at it
    if (toast_.rfind(Tr("Match with", "Partida con"), 0) == 0 && !snap.ready) toast_until_ = 0.0;
    // An unanswered invite keeps the notice pinned (off the court) until answered.
    std::string line = now < toast_until_ ? toast_ : std::string();
    if (line.empty() && asking_.empty() && !pending_.empty() && !InMatch() && !NbaQuickMatchBusy()) {
      line = Tr("You have an invitation from ", "Tienes una invitacion de ") + pending_;
    } else if (line.empty() && asking_.empty() && !pending_room_.empty() && CanAnswerRoom()) {
      line = Tr("You have an invitation to the room of ", "Tienes una invitacion a la sala de ") + pending_room_;
    }
    if (open_ || line.empty()) return;
    const bool for_room = line.find(Tr("to the room of", "a la sala de")) != std::string::npos;
    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float half = (std::clamp)(NbaDisplayFont()->CalcTextSizeA(20.0f, FLT_MAX, 0.0f, line.c_str()).x * 0.5f + 20.0f,
                                    270.0f, 630.0f);
    dl->AddRectFilled(fit.at(640 - half, 18), fit.at(640 + half, 78), kPlate, 8.0f * fit.s);
    dl->AddRect(fit.at(640 - half, 18), fit.at(640 + half, 78), kAccent, 8.0f * fit.s, 0, 2.0f * fit.s);
    Text(dl, fit, NbaDisplayFont(), 20, 640, 26, kName, line, 1);
    Text(dl, fit, NbaTextFont(), 14, 640, 54, kQuiet,
         line.rfind(Tr("You have", "Tienes"), 0) != 0 ? Tr("X on the main menu (F8 on keyboard)", "X en el menu principal (F8 en teclado)")
         : for_room                   ? Tr("X on the main menu or RB+X to answer (F8 on keyboard)", "X en el menu principal o RB+X para responder (F8 en teclado)")
         : CanAnswerRoom()            ? Tr("RB+X to answer (F8 on keyboard)", "RB+X para responder (F8 en teclado)")
                                      : Tr("You can answer after the game", "Podras responder al terminar la partida"),
         1);
  }

  // Mock-up panel: column on the right, with the game visible beside it.
  static constexpr float kPanel = 440.0f;

  static bool Over(const ImGuiIO& io, const ImVec2& a, const ImVec2& b) {
    return io.MousePos.x >= a.x && io.MousePos.x < b.x && io.MousePos.y >= a.y && io.MousePos.y < b.y;
  }

  static void Box(ImDrawList* dl, const Fit& fit, float x0, float y0, float x1, float y1, ImU32 fill, ImU32 edge,
                  float thick = 1.0f) {
    dl->AddRectFilled(fit.at(x0, y0), fit.at(x1, y1), fill, 4.0f * fit.s);
    dl->AddRect(fit.at(x0, y0), fit.at(x1, y1), edge, 4.0f * fit.s, 0, thick * fit.s);
  }

  static float Width(const Fit& fit, ImFont* font, float size, const std::string& text) {
    return font->CalcTextSizeA(size * fit.s, FLT_MAX, 0.0f, text.c_str()).x / fit.s;
  }

  // Small button aligned right at x1.
  static void Chip(ImDrawList* dl, const Fit& fit, float x1, float y, const std::string& text, ImU32 color) {
    if (text.empty()) return;
    const float w = Width(fit, NbaTextFont(), 13, text) + 18.0f;
    Box(dl, fit, x1 - w, y, x1, y + 22, kRowIdle, kEdge);
    Text(dl, fit, NbaTextFont(), 13, x1 - w * 0.5f, y + 4, color, text, 1);
  }

  static void Bars(ImDrawList* dl, const Fit& fit, float x, float y, bool on) {
    const float heights[3] = {on ? 8.0f : 4.0f, on ? 14.0f : 4.0f, on ? 10.0f : 4.0f};
    for (int k = 0; k < 3; ++k) {
      const float bx = x + 5.0f * float(k);
      dl->AddRectFilled(fit.at(bx, y + 14 - heights[k]), fit.at(bx + 3, y + 14), on ? kAccent : kEdge, fit.s);
    }
  }

  void Paint(ImGuiIO& io, const Snapshot& snap, const std::vector<Row>& rows) {
    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float right = (io.DisplaySize.x - fit.x) / fit.s;
    const float top = -fit.y / fit.s, bottom = (io.DisplaySize.y - fit.y) / fit.s;
    const float left = right - kPanel, mid = left + kPanel * 0.5f;
    const double now = ImGui::GetTime();
    dl->AddRectFilled(fit.at(left, top), fit.at(right, bottom), kPlate);
    dl->AddLine(fit.at(left, top), fit.at(left, bottom), kEdge, fit.s);

    // Cabecera
    const bool account = !Cfg().user.empty() && !Cfg().password.empty();
    Text(dl, fit, NbaDisplayFont(), 19, left + 18, 12, kName, "SERVER OPENJAM");
    if (account) {
      Text(dl, fit, NbaTextFont(), 14, left + 18, 38, snap.loaded ? kAccentText : kQuiet,
           Cfg().user + (snap.loaded ? Tr(" \xC2\xB7 online", " \xC2\xB7 en linea") : Tr(" \xC2\xB7 connecting", " \xC2\xB7 conectando")));
    }
    const int voice = NbaVoiceState();
    if (voice >= 0) {
      Chip(dl, fit, right - 18, 20, voice == 0 ? Tr("Mic on", "Mic activo") : voice == 1 ? Tr("Mic off", "Mic apagado") : Tr("Voice off", "Sin voz"),
           voice == 0 ? kAccentText : kBad);
      Text(dl, fit, NbaTextFont(), 11, right - 94, 25, kQuiet, "F10", 2);
    }
    dl->AddLine(fit.at(left, 62), fit.at(right, 62), kLine, fit.s);

    if (!account || !snap.loaded) {
      if (!account) {
        Text(dl, fit, NbaTextFont(), 18, mid, 320, kName, Tr("Your account is missing.", "Falta tu cuenta."), 1);
        Text(dl, fit, NbaTextFont(), 14, mid, 350, kQuiet, Tr("Set usuario= and clave= in openjam_online.ini", "Pon usuario= y clave= en openjam_online.ini"), 1);
      } else {
        Text(dl, fit, NbaTextFont(), 16, mid, 330, kQuiet, snap.problem.empty() ? Tr("Connecting...", "Conectando...") : snap.problem, 1);
      }
      Text(dl, fit, NbaTextFont(), 14, mid, 698, kQuiet, Tr("B / Esc: close", "B / Esc: cerrar"), 1);
      return;
    }

    // Pestanas
    const char* tab_names[3] = {Tr("Room", "Sala"), Tr("Friends", "Amigos"), Tr("Recent", "Recientes")};
    const size_t badge[3] = {snap.room_invites.size(), snap.invites.size() + snap.requests.size(), 0};
    const float tab_w = kPanel / 3.0f;
    for (int i = 0; i < 3; ++i) {
      const float x0 = left + float(i) * tab_w;
      const bool here = i == tab_;
      if (Over(io, fit.at(x0, 62), fit.at(x0 + tab_w, 96)) && ImGui::IsMouseClicked(0)) SetTab(i);
      if (here) {
        dl->AddRectFilled(fit.at(x0, 63), fit.at(x0 + tab_w, 96), kRowIdle);
        dl->AddRectFilled(fit.at(x0, 94), fit.at(x0 + tab_w, 96), kAccent);
      }
      std::string label = tab_names[i];
      if (badge[i]) label += " (" + std::to_string(badge[i]) + ")";
      Text(dl, fit, NbaDisplayFont(), 15, x0 + tab_w * 0.5f, 70, here ? kAccentText : kQuiet, label, 1);
    }
    dl->AddLine(fit.at(left, 96), fit.at(right, 96), kLine, fit.s);

    if (typing_) {
      if (chat_target_) {
        PaintChat(dl, fit, snap, left, right, 104, 420);
      } else {
        Text(dl, fit, NbaTextFont(), 14, left + 18, 104, kQuiet, Tr("Add a friend", "Agregar un amigo"));
      }
      PaintKeyboard(io, dl, fit, left, right, 428);
    } else {
      if (tab_ == kTabRoom) {
        PaintRoom(dl, fit, snap, rows, left, right);
      } else {
        PaintList(dl, fit, snap, rows, left, right);
      }
      if (snap.in_room) {
        dl->AddLine(fit.at(left, 444), fit.at(right, 444), kLine, fit.s);
        PaintChat(dl, fit, snap, left, right, 450, 604);
        PaintInput(io, dl, fit, rows, left, right);
      }
    }

    if (snap.message_seq != message_seq_) {
      message_seq_ = snap.message_seq;
      message_until_ = now + 6.0;
    }
    if (now < message_until_) Text(dl, fit, NbaTextFont(), 14, mid, 646, kOrange, snap.message, 1);

    if (typing_) {
      Text(dl, fit, NbaTextFont(), 13, mid, 680, kQuiet, Tr("A: type   X: delete   Y: space   Start: send   B: back", "A: escribir   X: borrar   Y: espacio   Start: enviar   B: volver"), 1);
      Text(dl, fit, NbaTextFont(), 13, mid, 700, kQuiet, Tr("Keyboard: type, Enter sends, Esc goes back", "Teclado: escribe, Enter envia, Esc vuelve"), 1);
      return;
    }
    if (rows.empty()) {
      Text(dl, fit, NbaTextFont(), 13, mid, 700, kQuiet, Tr("Left / Right: tabs     B / Esc: close", "Izq. / Der.: secciones     B / Esc: cerrar"), 1);
      return;
    }
    const Row& here = rows[size_t(chosen_)];
    const std::string hint = Hint(here, leader_);
    if (!hint.empty()) {
      const std::vector<std::string> parts = Wrap(hint, 62);
      for (size_t i = 0; i < parts.size() && i < 2; ++i) {
        Text(dl, fit, NbaTextFont(), 13, mid, 664 + float(i) * 17, kName, parts[i], 1);
      }
    }
    if (block_ask_ == here.who && now < block_until_ && CanBlock(here)) {
      Text(dl, fit, NbaTextFont(), 13, mid, 700, kOrange, Tr("Press Y again to block ", "Pulsa Y otra vez para bloquear a ") + here.who, 1);
    } else if (confirm_ == "k" + here.who && now < confirm_until_ && here.kind == Kind::kMember) {
      Text(dl, fit, NbaTextFont(), 13, mid, 700, kOrange, Tr("Press X again to kick ", "Pulsa X otra vez para sacar a ") + here.who, 1);
    } else {
      std::string keys;
      if (CanBlock(here)) keys += Tr("Y: block     ", "Y: bloquear     ");
      if (CanMute(here)) keys += Tr("LB / M: mute     ", "LB / M: silenciar     ");
      Text(dl, fit, NbaTextFont(), 13, mid, 700, kQuiet, keys + Tr("B / Esc: close", "B / Esc: cerrar"), 1);
    }
  }

  // Room tab: invites and members, free slots and the button row.
  void PaintRoom(ImDrawList* dl, const Fit& fit, const Snapshot& snap, const std::vector<Row>& rows, float left,
                 float right) {
    constexpr int kSlots = 8;
    constexpr float kFirst = 124, kPitch = 34;
    std::vector<int> list, buttons;
    for (int i = 0; i < int(rows.size()); ++i) {
      const Kind k = rows[size_t(i)].kind;
      if (k == Kind::kAccess || k == Kind::kLeave) {
        buttons.push_back(i);
      } else if (k != Kind::kChat) {
        list.push_back(i);
      }
    }
    if (snap.in_room) {
      Text(dl, fit, NbaTextFont(), 13, left + 18, 104, kQuiet,
           Tr("Room \xC2\xB7 ", "Sala \xC2\xB7 ") + std::to_string(snap.members.size()) + Tr(" of 8", " de 8"));
    }
    const int count = int(list.size());
    const int at = int(std::find(list.begin(), list.end(), chosen_) - list.begin());
    const int first = at < count ? std::clamp(at - kSlots / 2, 0, (std::max)(0, count - kSlots)) : 0;
    int drawn = 0;
    for (int n = first; n < count && drawn < kSlots; ++n, ++drawn) {
      const Row& row = rows[size_t(list[size_t(n)])];
      const float y = kFirst + float(drawn) * kPitch;
      if (list[size_t(n)] == chosen_) Box(dl, fit, left + 10, y, right - 10, y + 32, kRowChosen, kAccent, 2.0f);
      std::string name = row.who, sub, chip;
      ImU32 chip_color = kName;
      if (row.kind == Kind::kMember) {
        sub = row.tag == "LEADER"   ? Tr("Leader", "Lider")
              : row.tag == "ONLINE" ? Tr("Online", "En linea")
                                    : Tr("Offline", "Desconectado");
        if (IsMe(row.who)) {
          sub += Tr(" \xC2\xB7 you", " \xC2\xB7 tu");
        } else {
          chip = IsMuted(row.who) ? Tr("Muted", "Silenciado") : Tr("Mute", "Silenciar");
          if (IsMuted(row.who)) chip_color = kBad;
        }
      } else if (row.kind == Kind::kRoomInvite) {
        sub = Tr("Invites you to their room", "Te invita a su sala");
        chip = Tr("A Accept", "A Aceptar");
        chip_color = kAccentText;
      } else {  // any other row: its text and its label
        name = row.label;
        chip = TagText(row.tag);
      }
      Bars(dl, fit, left + 20, y + 9, row.kind == Kind::kMember && NbaVoiceTalking(row.who));
      Text(dl, fit, NbaDisplayFont(), 15, left + 46, y + 1, kName, name);
      Text(dl, fit, NbaTextFont(), 11, left + 46, y + 19, row.tag == "LEADER" ? kAccentText : kQuiet, sub);
      Chip(dl, fit, right - 18, y + 5, chip, chip_color);
    }
    if (snap.in_room) {
      const int open_slots = (std::min)(kSlots - drawn, kSlots - int(snap.members.size()));
      for (int i = 0; i < open_slots; ++i) {
        const float y = kFirst + float(drawn + i) * kPitch;
        Text(dl, fit, NbaTextFont(), 13, left + 46, y + 8, kFree, Tr("Open slot", "Libre"));
        dl->AddLine(fit.at(left + 18, y + 33), fit.at(right - 18, y + 33), kLine, fit.s);
      }
    } else {
      const float y = kFirst + float(drawn) * kPitch + 12, mid = (left + right) * 0.5f;
      Text(dl, fit, NbaTextFont(), 16, mid, y, kName, Tr("You are not in a room.", "No estas en una sala."), 1);
      Text(dl, fit, NbaTextFont(), 13, mid, y + 28, kQuiet, Tr("Friends tab: X or Start invites a friend", "En Amigos: X o Start invita a un amigo"), 1);
      Text(dl, fit, NbaTextFont(), 13, mid, y + 46, kQuiet, Tr("to your room (it is created for you).", "a tu sala (se crea sola)."), 1);
      Text(dl, fit, NbaTextFont(), 13, mid, y + 70, kQuiet, Tr("If a friend is in a public room, X joins it.", "Si un amigo tiene sala publica, X entra."), 1);
    }
    const float width = (kPanel - 36 - 12) / 3.0f;
    for (size_t n = 0; n < buttons.size(); ++n) {
      const Row& row = rows[size_t(buttons[n])];
      const float x = left + 18 + float(n) * (width + 6);
      const bool here = buttons[n] == chosen_;
      const std::string label = row.kind == Kind::kAccess  ? Tr("Access: ", "Acceso: ") + TagText(row.tag)
                                : std::string(Tr("Leave room", "Salir"));
      Box(dl, fit, x, 402, x + width, 432, here ? kRowChosen : kRowIdle, here ? kAccent : kEdge, here ? 2.0f : 1.0f);
      Text(dl, fit, NbaTextFont(), 13, x + width * 0.5f, 409, kName, label, 1);
    }
  }

  // Friends and Recent tabs: status dot, name and the button for what it does.
  void PaintList(ImDrawList* dl, const Fit& fit, const Snapshot& snap, const std::vector<Row>& rows, float left,
                 float right) {
    const int visible = snap.in_room ? 7 : 11;
    constexpr float kFirst = 104, kPitch = 46;
    const int count = int(rows.size());
    const int first = std::clamp(chosen_ - visible / 2, 0, (std::max)(0, count - visible));
    for (int i = first; i < (std::min)(count, first + visible); ++i) {
      const Row& row = rows[size_t(i)];
      const float y = kFirst + float(i - first) * kPitch;
      if (i == chosen_) Box(dl, fit, left + 10, y, right - 10, y + 44, kRowChosen, kAccent, 2.0f);
      dl->AddLine(fit.at(left + 18, y + 45), fit.at(right - 18, y + 45), kLine, fit.s);
      if (row.kind == Kind::kAdd) {
        Text(dl, fit, NbaDisplayFont(), 15, (left + right) * 0.5f, y + 12, kAccentText, row.label, 1);
        continue;
      }
      std::string name = row.who, sub, chip;
      ImU32 dot = kAccent;
      switch (row.kind) {
        case Kind::kInvite:  // the label says whether it is to play or to their Online Arena
          sub = row.label.find(Tr("their game", "su partida")) != std::string::npos
                    ? Tr("Invites you to their game", "Te invita a su partida")
                    : Tr("Invites you to play", "Te invita a jugar");
          chip = Tr("A Accept", "A Aceptar");
          dot = kOrange;
          break;
        case Kind::kRequest: sub = Tr("Wants to be your friend", "Quiere ser tu amigo"); chip = Tr("A Accept", "A Aceptar"); dot = kOrange; break;
        case Kind::kMate:
          sub = row.tag == "READY" ? Tr("Match ready", "Partida lista") : Tr("Waiting to play", "Esperando para jugar");
          chip = Tr("A Cancel", "A Cancelar");
          break;
        case Kind::kFriend:
          sub = row.tag == "IN MATCH"    ? Tr("In match", "Jugando")
                : row.tag == "SEARCHING" ? Tr("Searching", "Buscando partida")
                : row.tag == "IN ROOM"   ? Tr("In room", "En una sala")
                : row.online             ? Tr("Online", "En linea")
                                         : Tr("Offline", "Desconectado");
          chip = row.in_room ? Tr("X Join", "X Entrar") : row.online ? Tr("A Invite", "A Invitar") : "";
          dot = !row.online ? kFree : row.tag == "IN MATCH" ? kOrange : kAccent;
          break;
        case Kind::kRecent: sub = Tr("Played with you", "Jugaron juntos"); chip = Tr("A Add", "A Agregar"); dot = kEdge; break;
        case Kind::kBlocked: sub = Tr("Blocked", "Bloqueado"); chip = Tr("A Unblock", "A Desbloq."); dot = kBad; break;
        default: name = row.label; chip = TagText(row.tag); break;
      }
      if (row.kind != Kind::kBlocked && IsMuted(row.who)) sub += Tr(" \xC2\xB7 muted", " \xC2\xB7 silenciado");
      dl->AddCircleFilled(fit.at(left + 26, y + 22), 4.5f * fit.s, dot);
      if (const auto e = snap.editions.find(row.who); e != snap.editions.end()) name += "  \xC2\xB7  " + EditionText(e->second);
      if (const auto m = last_direct_.find(row.who); m != last_direct_.end()) {
        sub = Tr("Says: ", "Dice: ") + (m->second.size() > 44 ? Tail(m->second, 44) : m->second);
      }
      Text(dl, fit, NbaDisplayFont(), 15, left + 42, y + 4, row.online || row.kind != Kind::kFriend ? kName : kQuiet,
           name);
      Text(dl, fit, NbaTextFont(), 12, left + 42, y + 25, kQuiet, sub);
      Chip(dl, fit, right - 18, y + 11, chip, kAccentText);
    }
    if (tab_ == kTabRecent && count == 0) {
      Text(dl, fit, NbaTextFont(), 15, (left + right) * 0.5f, kFirst + 20, kQuiet, Tr("Nobody yet.", "Nadie todavia."), 1);
    }
  }

  // The text box at the bottom: it is the "Write a message" row of the Room tab.
  void PaintInput(ImGuiIO& io, ImDrawList* dl, const Fit& fit, const std::vector<Row>& rows, float left,
                  float right) {
    const bool room_tab = tab_ == kTabRoom;
    const bool here = room_tab && !rows.empty() && rows[size_t(chosen_)].kind == Kind::kChat;
    Box(dl, fit, left + 18, 610, right - 18, 640, kRowIdle, here ? kAccent : kEdge, here ? 2.0f : 1.0f);
    Text(dl, fit, NbaTextFont(), 14, left + 28, 617, kQuiet, room_tab ? Tr("Write a message", "Escribir un mensaje") : Tr("Write from the Room tab", "Escribe desde Sala"));
    if (!room_tab) return;
    Chip(dl, fit, right - 24, 614, Tr("Keyboard", "Teclado"), kName);
    if (Over(io, fit.at(left + 18, 610), fit.at(right - 18, 640)) && ImGui::IsMouseClicked(0)) StartTyping(true);
  }

  // On-screen keyboard (controller) with the line being typed; top = y of that line.
  void PaintKeyboard(ImGuiIO& io, ImDrawList* dl, const Fit& fit, float left, float right, float top) {
    Box(dl, fit, left + 18, top, right - 18, top + 30, kRowIdle, kAccent, 1.5f);
    if (typed_.empty()) {
      Text(dl, fit, NbaTextFont(), 14, left + 28, top + 7, kQuiet,
           !dm_to_.empty() ? Tr("Message to ", "Mensaje para ") + dm_to_ + "..."
           : chat_target_  ? std::string(Tr("Type a message...", "Escribe un mensaje..."))
                           : std::string(Tr("Type your friend's username...", "Escribe el usuario de tu amigo...")));
    } else {
      Text(dl, fit, NbaTextFont(), 15, left + 28, top + 6, kName,
           (dm_to_.empty() ? std::string() : Tr("To ", "Para ") + dm_to_ + ": ") + Tail(typed_, 34) + "_");
    }
    const float pitch_x = (kPanel - 36) / 10.0f, cell_w = pitch_x - 3, y0 = top + 38, pitch_y = 31, cell_h = 28;
    for (int r = 0; r < 5; ++r) {
      for (int c = 0; c < 10; ++c) {
        const float x = left + 19.5f + float(c) * pitch_x, y = y0 + float(r) * pitch_y;
        const bool over = Over(io, fit.at(x, y), fit.at(x + cell_w, y + cell_h));
        if (over && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) osk_r_ = r, osk_c_ = c;
        const bool here = r == osk_r_ && c == osk_c_;
        const bool caps_key = kOskRows[r][c] == '~';
        Box(dl, fit, x, y, x + cell_w, y + cell_h, here ? kRowChosen : kRowIdle,
            here || (caps_key && caps_) ? kAccent : kEdge, here ? 2.0f : 1.0f);
        Text(dl, fit, NbaDisplayFont(), 15, x + cell_w * 0.5f, y + 5, kName, OskKey(r, c, caps_), 1);
        if (over && ImGui::IsMouseClicked(0)) OskPress(r, c);
      }
    }
    // Mouse-only buttons (with a controller: Y, X, Start).
    const auto button = [&](float x0, float x1, const char* label, ImU32 fill) {
      const float y = y0 + 5 * pitch_y + 2;
      Box(dl, fit, x0, y, x1, y + 26, fill, kEdge);
      Text(dl, fit, NbaTextFont(), 13, (x0 + x1) * 0.5f, y + 6, kName, label, 1);
      return Over(io, fit.at(x0, y), fit.at(x1, y + 26)) && ImGui::IsMouseClicked(0);
    };
    if (button(left + 70, left + 220, Tr("Space", "Espacio"), kRowIdle)) AddText(" ");
    if (button(left + 226, left + 296, Tr("Delete", "Borrar"), kRowIdle)) Backspace();
    if (button(left + 302, left + 372, Tr("Send", "Enviar"), kPrimary)) Submit();
  }

  // Room chat between top and bottom: header and the last lines that fit.
  void PaintChat(ImDrawList* dl, const Fit& fit, const Snapshot& snap, float left, float right, float top,
                 float bottom) {
    constexpr float kPitchChat = 19;
    Text(dl, fit, NbaTextFont(), 13, left + 18, top, kQuiet, Tr("Room chat \xC2\xB7 room of ", "Chat \xC2\xB7 sala de ") + snap.room_leader);
    struct Out {
      std::string head, text;
      ImU32 color;
    };
    std::vector<Out> out;
    for (const auto& c : snap.chat) {
      const bool system = c.name == "*";
      const std::string head = system ? std::string() : c.name + ": ";
      const std::vector<std::string> parts = Wrap(head + c.text, 54);
      for (size_t i = 0; i < parts.size(); ++i) {
        const bool named = i == 0 && !head.empty() && parts[0].compare(0, head.size(), head) == 0;
        out.push_back({named ? head : std::string(), named ? parts[0].substr(head.size()) : parts[i],
                       system ? kQuiet : kName});
      }
    }
    const size_t fit_lines = size_t((bottom - top - 20) / kPitchChat);
    const size_t first = out.size() > fit_lines ? out.size() - fit_lines : 0;
    float y = bottom - float(out.size() - first) * kPitchChat;  // pinned to the bottom, as in the mock-up
    for (size_t i = first; i < out.size(); ++i, y += kPitchChat) {
      float x = left + 18;
      if (!out[i].head.empty()) {
        Text(dl, fit, NbaTextFont(), 14, x, y, kAccentText, out[i].head);
        x += Width(fit, NbaTextFont(), 14, out[i].head);
      }
      Text(dl, fit, NbaTextFont(), 14, x, y, out[i].color, out[i].text);
    }
    if (out.empty()) Text(dl, fit, NbaTextFont(), 13, left + 18, bottom - kPitchChat, kQuiet, Tr("No messages yet.", "Sin mensajes todavia."));
  }

  NbaHostPads pads_;
  bool open_ = false, draining_ = false, typing_ = false, last_combo_ = false;
  int chosen_ = 0;
  uint16_t last_ = 0;
  std::string typed_, toast_, asking_, pending_, pending_room_, block_ask_, confirm_;
  double block_until_ = 0.0, confirm_until_ = 0.0;
  bool loaded_ = false;
  std::set<std::string> seen_, answered_, answered_room_;
  std::set<std::string> arena_invites_;  // which of the invitations are to an arena
  std::map<std::string, unsigned> invite_numbers_;
  bool left_sent_ = false;  // arena_fuera already sent
  bool from_game_ = false;  // the window was opened by the game, not by the player
  bool road_room_ = false;  // see Snapshot::road_room
  bool yes_ = true, known_ = false, was_ready_ = false;
  double paired_at_ = 0.0;
  double asked_at_ = 0.0, cover_since_ = 0.0, cover_until_ = 0.0;
  bool covering_ = false;
  std::string dm_to_;
  std::map<std::string, std::string> last_direct_;
  std::string warning_;
  double warning_until_ = 0.0;
  double toast_until_ = 0.0, message_until_ = 0.0;
  unsigned message_seq_ = 0;
  // room and on-screen keyboard
  int tab_ = kTabFriends, room_seen_ = 0, osk_r_ = 1, osk_c_ = 0;
  bool in_room_ = false, leader_ = false, asking_room_ = false, chat_target_ = false, caps_ = false;
};

}  // namespace

std::unique_ptr<rex::ui::IDialog> NbaFriendsMake() {
  if (!Cfg().server.empty() && !Cfg().user.empty() && !Cfg().password.empty()) {
    static std::once_flag once;
    std::call_once(once, [] { std::thread(NetThread).detach(); });
  }
  return std::make_unique<Friends>();
}

// Same rule as the window (Pad), with an account set. In Online Arena the game, with that X, asked for the
// friends list, and both hangs of Dec 22 started right after it (cause unknown).
void NbaFriendsPadFilter(unsigned char* pad) {
  if (Cfg().server.empty() || Cfg().user.empty() || Cfg().password.empty()) return;
  if (!XOpensFriends()) return;
  pad[4] &= static_cast<unsigned char>(~(kX >> 8));
}

// The two places in the game that opened the 360 guide. They used to do nothing.
REX_HOOK_RAW(sub_8254B770) {  // XamShowFriendsUI
  (void)base;
  REXLOG_INFO("friends: the game asks for the friends list");
  g_want_open.store(true);
  ctx.r3.u64 = 0;
}

REX_HOOK_RAW(sub_8254B7E8) {  // XamShowGameInviteUI
  (void)base;
  REXLOG_INFO("friends: the game asks to invite to the match");
  g_want_open.store(true);
  ctx.r3.u64 = 0;
}
