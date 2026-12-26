// Arena invitations. The game already has the flow for an accepted Xbox invitation: a
// notification (0x02000002) and then XInviteGetAcceptedInfo. The runtime never raises it, so:
//  - the host's XSessionCreate is watched to keep its XSESSION_INFO;
//  - on the guest, the pending invitation is announced and answered in the game's own two places.

#include "session_invite.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>

void NbaArenaSessionStarted();  // apt_trace.cpp

namespace {

constexpr size_t kInfoSize = 60;      // XNKID(8) + XNADDR(36) + XNKEY(16)
constexpr size_t kInviteSize = 84;    // XINVITE_INFO
constexpr uint32_t kTitleId = 0x584111EC;
constexpr uint32_t kNoInvite = 255;   // the game's "nothing accepted" mark
constexpr int64_t kGiveUpMs = 60000;  // if the game never reads it

std::mutex g_lock;
std::atomic<bool> g_lobby{false};  // see NbaSessionInLobby
std::array<uint8_t, kInfoSize> g_host{};
bool g_have_host = false;

std::array<uint8_t, kInviteSize> g_invite{};
bool g_pending = false;
bool g_announced = false;
int64_t g_until = 0;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

int Digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool FromHex(const std::string& text, uint8_t* out, size_t size) {
  if (text.size() != size * 2) return false;
  for (size_t i = 0; i < size; ++i) {
    const int high = Digit(text[2 * i]), low = Digit(text[2 * i + 1]);
    if (high < 0 || low < 0) return false;
    out[i] = static_cast<uint8_t>(high * 16 + low);
  }
  return true;
}

void Put32(uint8_t* at, uint32_t value) {
  for (int i = 0; i < 4; ++i) at[i] = static_cast<uint8_t>(value >> (24 - 8 * i));
}

uint32_t Get32(const uint8_t* at) {
  uint32_t value = 0;
  for (int i = 0; i < 4; ++i) value = value << 8 | at[i];
  return value;
}

}  // namespace

bool NbaSessionInLobby() { return g_lobby.load(); }

std::string NbaSessionInviteHost() {
  std::lock_guard<std::mutex> guard(g_lock);
  if (!g_have_host) return {};
  static const char* digits = "0123456789ABCDEF";
  std::string out;
  for (uint8_t byte : g_host) {
    out += digits[byte >> 4];
    out += digits[byte & 15];
  }
  return out;
}

void NbaSessionInviteSet(const std::string& blob) {
  const size_t one = blob.find(':');
  const size_t two = one == std::string::npos ? std::string::npos : blob.find(':', one + 1);
  std::array<uint8_t, kInviteSize> invite{};
  if (two == std::string::npos || !FromHex(blob.substr(0, one), invite.data() + 20, kInfoSize) ||
      !FromHex(blob.substr(one + 1, two - one - 1), invite.data() + 8, 8) ||
      !FromHex(blob.substr(two + 1), invite.data(), 8)) {
    REXLOG_WARN("arena invite: bad data from the server ({} characters)", blob.size());
    return;
  }
  Put32(invite.data() + 16, kTitleId);
  Put32(invite.data() + 80, 1);  // fFromGameInvite
  std::lock_guard<std::mutex> guard(g_lock);
  g_invite = invite;
  g_pending = true;
  g_announced = false;
  g_until = NowMs() + kGiveUpMs;
  REXLOG_INFO("arena invite: ready for the game");
}

// XSessionCreate(flags, user, public, private, nonce, session info, overlapped, handle)
extern "C" REX_FUNC(__imp__sub_82A8E1F0);
REX_HOOK_RAW(sub_82A8E1F0) {
  const uint32_t flags = ctx.r3.u32;
  const uint32_t info = ctx.r8.u32;
  __imp__sub_82A8E1F0(ctx, base);
  NbaArenaSessionStarted();
  REXLOG_INFO("arena invite: XSessionCreate flags {}", flags);
  // Presence sessions: a room is 1070/1071; a match also has arbitration (0x10), 1854/1855.
  if (flags & 2) g_lobby.store((flags & 0x10) == 0);
  if ((flags & 3) != 3 || info == 0) return;  // only the one we host and that shows presence
  std::array<uint8_t, kInfoSize> copy{};
  std::memcpy(copy.data(), base + info, kInfoSize);
  if (copy[0] == 0) {
    REXLOG_WARN("arena invite: session created (flags {}) without data", flags);
    return;
  }
  std::lock_guard<std::mutex> guard(g_lock);
  g_host = copy;
  g_have_host = true;
  REXLOG_INFO("arena invite: hosting a session (flags {})", flags);
}

// The tick that asks XNotifyGetNext for an accepted invitation while its field says 255.
extern "C" REX_FUNC(__imp__sub_82823840);
REX_HOOK_RAW(sub_82823840) {
  const uint32_t field = ctx.r3.u32 + 0x10000 + 13384;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    if (g_pending) {
      const uint32_t stored = Get32(base + field);
      if (NowMs() > g_until) {
        g_pending = false;
        if (g_announced && stored == 0) Put32(base + field, kNoInvite);
        REXLOG_WARN("arena invite: the game never read it (announced: {})", g_announced);
      } else if (!g_announced && stored == kNoInvite) {
        Put32(base + field, 0);  // player one accepted it
        g_announced = true;
        REXLOG_INFO("arena invite: handed to the game");
      }
    }
  }
  __imp__sub_82823840(ctx, base);
}

// XInviteGetAcceptedInfo(user, XINVITE_INFO*)
extern "C" REX_FUNC(__imp__sub_82A8C680);
REX_HOOK_RAW(sub_82A8C680) {
  {
    std::lock_guard<std::mutex> guard(g_lock);
    if (g_pending && ctx.r4.u32 != 0) {
      std::memcpy(base + ctx.r4.u32, g_invite.data(), kInviteSize);
      g_pending = false;
      ctx.r3.u64 = 0;
      REXLOG_INFO("arena invite: the game read the invitation");
      return;
    }
  }
  __imp__sub_82A8C680(ctx, base);
}

// Diagnostic: the Playgroups notification dispatcher. Says which handler receives each room notice
// (0x33 = you joined), to find out why a guest's game ignores it.
extern "C" REX_FUNC(__imp__sub_826F9528);
REX_HOOK_RAW(sub_826F9528) {
  const uint32_t self = ctx.r3.u32;
  const uint32_t command = ctx.r4.u32 & 0xFFFF;
  if (command >= 0x32 && command <= 0x35 && self != 0) {
    const uint32_t at = self + 36;
    REXLOG_INFO("[DIAG] room notice {:#x}: component {:08X} +36: {:08X} {:08X} {:08X} {:08X} {:08X} {:08X}", command,
                self, Get32(base + at), Get32(base + at + 4), Get32(base + at + 8), Get32(base + at + 12),
                Get32(base + at + 16), Get32(base + at + 20));
    for (uint32_t off = 52; off <= 132; off += 16) {
      REXLOG_INFO("[DIAG] room notice +{}: {:08X} {:08X} {:08X} {:08X}", off, Get32(base + self + off),
                  Get32(base + self + off + 4), Get32(base + self + off + 8), Get32(base + self + off + 12));
    }
  }
  __imp__sub_826F9528(ctx, base);
}

// Diagnostic: the handler of notice 0x32 (the laptop froze right after it). Remove before publishing.
extern "C" REX_FUNC(__imp__sub_82690CB0);
REX_HOOK_RAW(sub_82690CB0) {
  REXLOG_INFO("[DIAG] aviso 0x32: r3 {:08X} r4 {:08X}", ctx.r3.u32, ctx.r4.u32);
  __imp__sub_82690CB0(ctx, base);
}

// Diagnostic: ProtoTunnel receive(tunnel object, out, size, packet, length, sockaddr). Says which
// tunnel took each packet. Logs only when something changes. Remove before publishing.
extern "C" REX_FUNC(__imp__sub_82846208);
REX_HOOK_RAW(sub_82846208) {
  constexpr uint32_t kTunnels = 4, kFirst = 148, kSize = 2992;
  const auto get16 = [](const uint8_t* at) -> uint32_t { return at[0] << 8 | at[1]; };
  const uint32_t tunnels = ctx.r3.u32;
  const uint32_t packet = ctx.r6.u32;
  const uint32_t length = ctx.r7.u32;
  const uint32_t from = ctx.r8.u32;
  if (tunnels == 0 || packet == 0 || from == 0) {
    __imp__sub_82846208(ctx, base);
    return;
  }
  // Read before the call: the game rewrites the packet and the sender address.
  const uint32_t port = get16(base + from + 2);
  const uint32_t address = Get32(base + from + 4);
  uint8_t head[8] = {};
  std::memcpy(head, base + packet, length < 8 ? length : 8);
  uint32_t before[kTunnels];
  for (uint32_t i = 0; i < kTunnels; ++i) before[i] = get16(base + tunnels + kFirst + i * kSize + 668);

  __imp__sub_82846208(ctx, base);

  const int32_t result = ctx.r3.s32;
  uint32_t count = Get32(base + tunnels + 20);
  if (count > kTunnels) count = kTunnels;
  int32_t taken = -1;
  for (uint32_t i = 0; i < count; ++i) {
    if (get16(base + tunnels + kFirst + i * kSize + 668) != before[i]) taken = static_cast<int32_t>(i);
  }

  static std::mutex lock;
  static std::array<uint32_t, 1 + kTunnels * 5> last_table{};
  static std::array<uint32_t, 5> last_packet{};
  static uint32_t repeated = 0;
  std::lock_guard<std::mutex> guard(lock);

  // Fix: one side can drop its tunnel and open a new one while the other keeps the old one. The new
  // one only accepts packets carrying our id (port 7), which the old one no longer sends: ask for it
  // again when the other side's id arrives marked "I have not fixed you yet" (byte 5 = 0).
  static bool rearmed[kTunnels] = {};
  if (result > 0 && result <= 16 && taken >= 0) {
    uint8_t* tunnel = base + tunnels + kFirst + static_cast<uint32_t>(taken) * kSize;
    uint32_t data = 2 + 2 * static_cast<uint32_t>(result);
    bool id_seen = false, peer_is_new = false;
    for (int32_t i = 0; i < result && data <= length; ++i) {
      const uint32_t header = get16(base + packet + 2 + 2 * i);
      if ((header & 0xF) == 7 && data + 6 <= length) {
        id_seen = true;
        peer_is_new = base[packet + data + 5] == 0;
      }
      data += header >> 4;
    }
    if (tunnel[1696] == 1 && peer_is_new && tunnel[1700] == 0) {
      tunnel[1700] = 1;
      rearmed[taken] = true;
      REXLOG_INFO("tunnel {}: the other side started over, sending our id again", taken);
    } else if (rearmed[taken] && !id_seen) {
      tunnel[1700] = 0;
      rearmed[taken] = false;
      REXLOG_INFO("tunnel {}: the other side has our id", taken);
    }
  }

  std::array<uint32_t, 1 + kTunnels * 5> table{count};
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* at = base + tunnels + kFirst + i * kSize;
    uint32_t* row = table.data() + 1 + i * 5;
    row[0] = Get32(at);                 // id of the other side
    row[1] = Get32(at + 4);             // address
    row[2] = get16(at + 44);            // port
    row[3] = get16(at + 1696);          // address fixed, users
    row[4] = at[1700];                  // hello still pending
  }
  if (table != last_table) {
    last_table = table;
    REXLOG_INFO("[DIAG] tunnel table {:08X}: {} tunnels", tunnels, count);
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t* row = table.data() + 1 + i * 5;
      REXLOG_INFO("[DIAG] tunnel {}: id {:08X} addr {:08X}:{} pinned/uses {:04X} pending greeting {}", i, row[0], row[1],
                  row[2], row[3], row[4]);
    }
  }

  const std::array<uint32_t, 5> seen{address, port, static_cast<uint32_t>(taken),
                                     result > 0 ? 1u : static_cast<uint32_t>(result), length};
  if (seen != last_packet || ++repeated >= 500) {
    last_packet = seen;
    REXLOG_INFO(
        "[DIAG] tunnel packet from {:08X}:{} len {} [{:02X}{:02X}{:02X}{:02X} {:02X}{:02X}{:02X}{:02X}] -> tunnel {} "
        "result {} (identical before: {})",
        address, port, length, head[0], head[1], head[2], head[3], head[4], head[5], head[6], head[7], taken, result,
        repeated);
    repeated = 0;
  }
}

// Diagnostic: the online session state machine of a match. In a match that stays "synchronizing"
// the guest never sends its first data block (SUSR): these say whether its machine was never
// started or where it stopped. Remove before publishing.
extern "C" REX_FUNC(__imp__sub_8265C758);  // set state(object, state)
REX_HOOK_RAW(sub_8265C758) {
  REXLOG_INFO("[DIAG] match state: object {:08X} state {} from {:08X}", ctx.r3.u32, ctx.r4.u32,
              static_cast<uint32_t>(ctx.lr));
  __imp__sub_8265C758(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_826705D0);  // starts the exchange (SARB, SRAD, SUSR)
REX_HOOK_RAW(sub_826705D0) {
  REXLOG_INFO("[DIAG] match state: exchange starts, object {:08X} from {:08X}", ctx.r3.u32 - 20,
              static_cast<uint32_t>(ctx.lr));
  __imp__sub_826705D0(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_826704F8);  // event(object, ?, event, data)
REX_HOOK_RAW(sub_826704F8) {
  REXLOG_INFO("[DIAG] match state: event {} object {:08X} from {:08X}", ctx.r5.u32, ctx.r3.u32,
              static_cast<uint32_t>(ctx.lr));
  __imp__sub_826704F8(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_8266E678);  // goes to state 9 only if byte +429 is set
REX_HOOK_RAW(sub_8266E678) {
  REXLOG_INFO("[DIAG] match state: step to 9, object {:08X} mark {} from {:08X}", ctx.r3.u32 - 20,
              base[ctx.r3.u32 + 429], static_cast<uint32_t>(ctx.lr));
  __imp__sub_8266E678(ctx, base);
}

// Diagnostic: after the exchange the host's referee has to send the first 'A' message by itself.
// These tell apart "it never asked", "a member is missing" and "neither thinks it is the referee".
// Remove before publishing.
namespace {
// Logs a line only when what it says changes (some of these run every frame).
void LogIfChanged(uint32_t key, uint64_t value, const char* what) {
  static std::mutex mutex;
  static std::map<uint64_t, uint64_t> last;
  std::lock_guard<std::mutex> guard(mutex);
  const uint64_t slot = (static_cast<uint64_t>(key) << 32) | static_cast<uint8_t>(what[0]);
  const auto found = last.find(slot);
  if (found != last.end() && found->second == value) return;
  last[slot] = value;
  REXLOG_INFO("[DIAG] referee: {} {:08X} = {:016X}", what, key, value);
}
}  // namespace

extern "C" REX_FUNC(__imp__sub_8265CA18);  // players: +48 count, +52 my index, +56 self
REX_HOOK_RAW(sub_8265CA18) {
  const uint32_t main = ctx.r3.u32;
  __imp__sub_8265CA18(ctx, base);
  if (main) {
    LogIfChanged(main, (static_cast<uint64_t>(Get32(base + main + 48)) << 32) | Get32(base + main + 52),
                 "players|index");
  }
}

extern "C" REX_FUNC(__imp__sub_8266DFB8);  // the referee is asked for something
REX_HOOK_RAW(sub_8266DFB8) {
  REXLOG_INFO("[DIAG] referee: request, channel {:08X} from {:08X}", ctx.r3.u32, static_cast<uint32_t>(ctx.lr));
  __imp__sub_8266DFB8(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_8266B6A8);
REX_HOOK_RAW(sub_8266B6A8) {
  REXLOG_INFO("[DIAG] referee: send path I, channel {:08X} from {:08X}", ctx.r3.u32,
              static_cast<uint32_t>(ctx.lr));
  __imp__sub_8266B6A8(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_8266AA60);  // false = a member is not complete: nothing is sent
REX_HOOK_RAW(sub_8266AA60) {
  const uint32_t self = ctx.r3.u32;
  __imp__sub_8266AA60(ctx, base);
  LogIfChanged(self, ctx.r3.u32 & 0xFF, "all complete");
}

extern "C" REX_FUNC(__imp__sub_8265ED18);  // is this member complete
REX_HOOK_RAW(sub_8265ED18) {
  const uint32_t member = ctx.r3.u32;
  __imp__sub_8265ED18(ctx, base);
  if (member) {
    LogIfChanged(member, (static_cast<uint64_t>(Get32(base + member + 112)) << 32) |
                             (static_cast<uint64_t>(base[member + 116]) << 8) | (ctx.r3.u32 & 0xFF),
                 "member threshold|mark|complete");
  }
}

extern "C" REX_FUNC(__imp__sub_8266E148);  // message of the referee channel: I, R, A or X
REX_HOOK_RAW(sub_8266E148) {
  REXLOG_INFO("[DIAG] referee: message arrives '{}', channel {:08X}",
              ctx.r5.u32 ? static_cast<char>(base[ctx.r5.u32]) : '?', ctx.r3.u32);
  __imp__sub_8266E148(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_8265C8B0);  // subscribes a channel (r4 = tag)
REX_HOOK_RAW(sub_8265C8B0) {
  const uint32_t tag = ctx.r4.u32;
  __imp__sub_8265C8B0(ctx, base);
  REXLOG_INFO("[DIAG] referee: subscription {:08X} result {:08X}", tag, ctx.r3.u32);
}
