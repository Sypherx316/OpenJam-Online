// NBA JAM: On Fire Edition - online mode hooks
//
// The same as Xenia's patches (patch.toml) did, but as mid-ASM hooks:
//
//  * sub_8265A700 compares the server's roster version with the local one and, if
//    they differ, tries to download it ("Unable to download the latest roster"). EA no longer
//    publishes rosters: answer 1 (up to date).
//  * sub_8265A758 is the same for the "custom data file" (OSDK_CUSTOM_DATA).
//  * 0x82823F28 (NetConnStartup, "mr r24,r18"): without -nosecure NetConn+467 stays 1 and
//    DirtySock sends EVERYTHING to the XLSP server. With OPENJAM_DIRECT=1 it is left at 0 and each
//    game sends straight to the other (UDP 3659 must be opened). Without that variable the
//    server's relay is used (default: no ports to open).
//
// They are portable: they touch nothing Windows-specific.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>

bool NbaOnlineRosterOk(PPCRegister& r3) {
  r3.u64 = 1;
  return true;
}

bool NbaOnlineCustomDataOk(PPCRegister& r3) {
  r3.u64 = 1;
  return true;
}

void NbaOnlineDirect(PPCRegister& r24) {
  static const bool direct = [] {
    const char* v = std::getenv("OPENJAM_DIRECT");
    return v && *v && *v != '0';
  }();
  if (direct) {
    r24.u64 = 0;
  }
}

// DirtySock SocketControl (0x828295F8). When leaving a match the game (sub_8261F8D8) deletes the
// "everything -> server IP" rule ('xmap' with new IP 0, and 'xdns' 0), but NetConn only sets it
// again on connecting. The next match tried to talk directly to the other console and froze.
// The deletion is ignored.
extern "C" REX_FUNC(__imp__sub_828295F8);

namespace {
// The rule is {ip, mask, new ip}; the game passes it on its stack (low memory, no physical offset).
bool NewIpIsZero(const uint8_t* base, uint32_t rule) {
  uint32_t new_ip;
  std::memcpy(&new_ip, base + rule + 8, sizeof(new_ip));
  return new_ip == 0;  // zero is zero in any byte order
}

// Copy of the "everything -> server" rule as the game set it (guest bytes, unconverted).
uint8_t g_server_rule[20];
std::atomic<bool> g_have_server_rule{false};

bool IsCatchAll(const uint8_t* rule) {  // ip 0, mask 0, new ip other than 0
  uint32_t word[3];
  std::memcpy(word, rule, sizeof(word));
  return word[0] == 0 && word[1] == 0 && word[2] != 0;
}
}  // namespace

REX_HOOK_RAW(sub_828295F8) {
  constexpr uint32_t kXmap = 0x786D6170;  // 'xmap'
  constexpr uint32_t kXdns = 0x78646E73;  // 'xdns'
  const uint32_t selector = ctx.r4.u32;
  const bool clears_map =
      selector == kXmap && ctx.r6.u32 != 0 && NewIpIsZero(base, ctx.r6.u32);
  if (clears_map || (selector == kXdns && ctx.r5.u32 == 0)) {
    ctx.r3.u64 = 0;
    return;
  }
  if (selector == kXmap && ctx.r6.u32 != 0 && ctx.r5.u32 != 0 && IsCatchAll(base + ctx.r6.u32)) {
    std::memcpy(g_server_rule, base + ctx.r6.u32, sizeof(g_server_rule));
    g_have_server_rule.store(true, std::memory_order_release);
  }
  __imp__sub_828295F8(ctx, base);
}

// The "SYNC AI" screen (0x82660E68) can NOT be skipped: each PC sends what its AI learned
// (realaisave.bin) and without that exchange the match is cut at start (tested, round 77).

// Translation of the destination address of each send (0x82827F88). The rule was lost through a path
// that does not go through the deletion above and the next match talked directly and froze. Here,
// wherever it comes from, if the table (state+8, state = [0x82BE70C0]) is empty it is put back.
extern "C" REX_FUNC(__imp__sub_82827F88);
REX_HOOK_RAW(sub_82827F88) {
  if (g_have_server_rule.load(std::memory_order_acquire)) {
    uint32_t state;
    std::memcpy(&state, base + 0x82BE70C0u, sizeof(state));
    state = __builtin_bswap32(state);
    if (state != 0) {
      uint8_t* first = base + state + 8;
      static constexpr uint8_t kEmpty[12] = {};
      if (std::memcmp(first, kEmpty, sizeof(kEmpty)) == 0) {
        std::memcpy(first, g_server_rule, sizeof(g_server_rule));
      }
    }
  }
  __imp__sub_82827F88(ctx, base);
}

// LoadIspAccountInfo (sub_825D1DF0) waits 20 s for the account country, which this port never
// delivers ("ZZ" = unknown), then carries on anyway. Expire that one deadline at once.
// this+52 = state (1 = waiting), this+56 = deadline, r4 = now (ms). Guest memory is big endian.
extern "C" REX_FUNC(__imp__sub_825D1DF0);
REX_HOOK_RAW(sub_825D1DF0) {
  const uint32_t self = ctx.r3.u32;
  const uint32_t now = __builtin_bswap32(ctx.r4.u32);
  __imp__sub_825D1DF0(ctx, base);
  uint32_t state;
  std::memcpy(&state, base + self + 52, sizeof(state));
  if (__builtin_bswap32(state) == 1) {
    std::memcpy(base + self + 56, &now, sizeof(now));
  }
}
