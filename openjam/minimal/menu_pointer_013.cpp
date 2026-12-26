// NBA JAM: On Fire Edition - pointing at the main menu with the mouse
//
// The game has no pointer of its own, so the port works the menu for it: it
// reads which row is highlighted, sends up or down until the row under the
// mouse is the highlighted one, and for a click then sends A.
//
// The menu is a script object (class IconControllableList) living in guest
// memory. A script object keeps its members as pairs of pointers, name then
// value, so the list is found by looking for the member names. The same object
// serves the main menu and its submenus (Options), with m_aCurrentMenu
// changing between them.
//
// Where the rows are drawn is fixed, measured off the screen.

#include "generated/default/nbajam_ofe_funcs.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include <cstdio>
#include <cstdlib>
#endif

#include <algorithm>
#include <atomic>
#include <string>
#include <mutex>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <rex/logging.h>

#include "apt_trace.h"
#include "guest_base.h"
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>

#include "host.h"

bool NbaMatchOnScreen();  // minimal/ultrawide.cpp
int NbaFrontEndArena();  // src/apt_trace.cpp
bool NbaSessionInLobby();  // src/session_invite.cpp
void NbaSessionInviteSet(const std::string& blob);  // src/session_invite.cpp

namespace {

// The mouse, in heights of the 16:9 picture: u from its centre line, v from its
// top. Written by the UI thread.
std::atomic<float> g_u{9.0f}, g_v{9.0f};

constexpr float kRowsLeft = -0.62f, kRowsRight = -0.14f;
constexpr float kFirstRow = 0.4755f, kRowHeight = 0.045f;  // centres

// Where the game's script objects have been seen to live.
constexpr uint32_t kHeapFrom = 0xBA000000u, kHeapTo = 0xBE000000u;

bool Readable(uint32_t addr, uint32_t len) {
  return addr >= kHeapFrom && addr < 0xC0000000u &&
         NbaReadable(reinterpret_cast<const void*>(NbaGuestBase() + addr), len);
}

const uint8_t* At(uint32_t addr) {
  return reinterpret_cast<const uint8_t*>(NbaGuestBase() + addr);
}

uint32_t Word(uint32_t addr) {
  if (!Readable(addr, 4)) return 0;
  const uint8_t* p = At(addr);
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

// A member's name is a string object with its characters eight bytes in.
bool Named(uint32_t member, const char* name) {
  const uint32_t string = Word(member);
  const uint32_t n = uint32_t(std::strlen(name)) + 1;
  return string && Readable(string + 8, n) && std::memcmp(At(string + 8), name, n) == 0;
}

struct List {
  uint32_t index = 0;  // the m_iCurrentIndex member
  uint32_t menu = 0;   // the m_aCurrentMenu member
};

bool Read(const List& list, int& current, int& count) {
  if (!list.index || !Named(list.index, "m_iCurrentIndex") ||
      !Named(list.menu, "m_aCurrentMenu")) {
    return false;
  }
  const uint32_t value = Word(list.index + 4);
  const uint32_t type = Word(value + 4) & 0xFF;
  const uint32_t raw = Word(value + 8);
  if (type == 0x06) {
    float f;
    std::memcpy(&f, &raw, 4);
    if (!(f >= 0.0f && f < 64.0f)) return false;
    current = int(f);
  } else if (type == 0x07) {
    current = int(raw);
  } else {
    return false;
  }
  count = int(Word(Word(list.menu + 4) + 0x28));  // the array's length
  return count >= 2 && count <= 12 && current >= 0 && current < count;
}

// Calls `found` with every heap address that holds the given bytes. Windows is
// asked once per block of memory: asking page by page took seconds.
#ifndef _WIN32
// Linux: the readable blocks of the process memory come from /proc/self/maps.
template <class Found>
void Search(const void* bytes, uint32_t n, uint32_t step, Found found) {
  const uint8_t first = *static_cast<const uint8_t*>(bytes);
  const uint8_t* lo = At(kHeapFrom);
  const uint8_t* hi = At(kHeapTo);
  std::FILE* maps = std::fopen("/proc/self/maps", "r");
  if (!maps) return;
  char line[512];
  while (std::fgets(line, sizeof(line), maps)) {
    unsigned long long a = 0, b = 0;
    char perms[8] = {};
    if (std::sscanf(line, "%llx-%llx %7s", &a, &b, perms) != 3) continue;
    if (perms[0] != 'r') continue;
    const uint8_t* start = (std::max)(reinterpret_cast<const uint8_t*>(a), lo);
    const uint8_t* end = (std::min)(reinterpret_cast<const uint8_t*>(b), hi);
    if (start >= end) continue;
    const uint32_t from = uint32_t(start - lo) + kHeapFrom;
    const uint32_t size = uint32_t(end - start);
    const uint8_t* p = start;
    for (uint32_t i = 0; i + n <= size; i += step) {
      if (p[i] == first && std::memcmp(p + i, bytes, n) == 0) found(from + i);
    }
  }
  std::fclose(maps);
}
#else
template <class Found>
void Search(const void* bytes, uint32_t n, uint32_t step, Found found) {
  const uint8_t first = *static_cast<const uint8_t*>(bytes);
  for (uint32_t from = kHeapFrom; from < kHeapTo;) {
    MEMORY_BASIC_INFORMATION block{};
    if (!VirtualQuery(At(from), &block, sizeof(block))) return;
    const uint64_t left = reinterpret_cast<const uint8_t*>(block.BaseAddress) + block.RegionSize -
                          At(from);
    const uint32_t size = uint32_t((std::min<uint64_t>)(left, kHeapTo - from));
    const DWORD readable = PAGE_READONLY | PAGE_READWRITE;
    if (block.State == MEM_COMMIT && (block.Protect & readable) && !(block.Protect & PAGE_GUARD)) {
      const uint8_t* p = At(from);
      for (uint32_t i = 0; i + n <= size; i += step) {
        if (p[i] == first && std::memcmp(p + i, bytes, n) == 0) found(from + i);
      }
    }
    if (!size) return;
    from += size;
  }
}
#endif

List Find() {
  uint32_t strings[8];
  int n = 0;
  static constexpr char kName[] = "m_iCurrentIndex";
  Search(kName, sizeof(kName), 4, [&](uint32_t at) {
    if (n < 8) strings[n++] = at - 8;
  });
  List result;
  for (int i = 0; i < n && !result.index; ++i) {
    const uint32_t s = strings[i];
    const uint8_t big[4] = {uint8_t(s >> 24), uint8_t(s >> 16), uint8_t(s >> 8), uint8_t(s)};
    Search(big, 4, 4, [&](uint32_t member) {
      if (result.index) return;
      // Other lists have an index too; the menu's has m_aCurrentMenu close by.
      for (uint32_t other = member - 0xC0; other <= member + 0x40; other += 4) {
        if (Named(other, "m_aCurrentMenu")) {
          const List list{member, other};
          int current, count;
          if (Read(list, current, count)) result = list;
          return;
        }
      }
    });
  }
  return result;
}

int RowUnder(float u, float v, int count) {
  if (u < kRowsLeft || u > kRowsRight) return -1;
  const int row = int(std::floor((v - kFirstRow) / kRowHeight + 0.5f));
  return row >= 0 && row < count ? row : -1;
}

}  // namespace

// Called every UI frame with where the mouse is.
void NbaPointerAt(float u, float v) {
  g_u = u;
  g_v = v;
}

// Called once per pad read of player one. Returns true while the main menu is
// up, which means the left button is dealt with here; `bits` gets the pad
// buttons to hold.
bool NbaMenuPointer(bool left_down, bool allowed, uint16_t& bits) {
  using Clock = std::chrono::steady_clock;
  static List list;
  static Clock::time_point searched{}, give_up{};
  static int before = -1, reads_left = 0, waited = 0;
  static int target = -1;
  static bool click = false, was_down = false;
  static uint16_t pressing = 0;
  static float last_u = 9.0f, last_v = 9.0f;

  const bool pressed = left_down && !was_down;
  was_down = left_down;
  const auto now = Clock::now();
  const float u = g_u.load(), v = g_v.load();
  const bool moved = std::fabs(u - last_u) > 0.003f || std::fabs(v - last_v) > 0.003f;
  last_u = u;
  last_v = v;

  int current = 0, count = 0;
  bool up = allowed && NbaFrontEndOnMainMenu();
  if (up && !Read(list, current, count)) {
    // Looking through the heap takes a few milliseconds, so not every frame.
    if (now - searched > std::chrono::seconds(2)) {
      searched = now;
      list = Find();
      REXLOG_INFO("menu pointer: list {} in {} ms", list.index ? "found" : "not found",
                  std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - now).count());
    }
    up = Read(list, current, count);
  }
  if (!up) {
    target = -1;
    click = false;
    pressing = 0;
    reads_left = 0;
    return false;
  }

  const int row = RowUnder(u, v, count);
  if (row >= 0 && (pressed || (moved && !click))) {
    target = row;
    click = pressed;
    give_up = now + std::chrono::seconds(2);
  }

  // One press at a time, counted in reads of the pad (one a frame): held for
  // one, released for one, and the next as soon as the highlight has moved.
  if (reads_left > 0) {
    if (--reads_left >= 1) bits |= pressing;
  } else if (pressing && current == before && ++waited < 4) {
    // the game has not moved the highlight yet
  } else {
    pressing = 0;
    if (target >= 0 && (target >= count || now > give_up)) {
      target = -1;
      click = false;
    }
    if (target >= 0) {
      if (current != target) {
        const int down = (target - current + count) % count;
        pressing = down <= count / 2 ? 0x0002 : 0x0001;  // d-pad down : up
        before = current;
        reads_left = 1;
        waited = 0;
        bits |= pressing;
      } else {
        if (click) {
          bits |= 0x1000;  // A, held for this read and the next
          pressing = 0x1000;
          before = -1;
          reads_left = 2;
        }
        target = -1;
        click = false;
      }
    }
  }
  return true;
}

// ---------------------------------------------------------------- Automatic quick match
//
// On accepting an invite, both PCs search for a match without anyone touching anything: from the main
// menu it goes down to Online Arena and presses A; there it keeps pressing A until the game says it is searching.
// In the menu A is pressed only once, because on the "connecting" notice A cancels.

namespace {

std::atomic<int64_t> g_quick_until{0};  // clock milliseconds; 0 = nothing to do
std::atomic<bool> g_quick_new{false};
std::atomic<bool> g_searching{false};  // the game is already searching
std::mutex g_join_lock;
std::string g_join;  // invite to an Arena: just enter and hand it to the game, no search

int64_t ClockMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// After a match the 3D camera may stay on in the menus and NbaMatchOnScreen() does not turn off.
// When arming we decide whether it is stale; then it does not count until it turns off once. The screen cannot
// be checked on every read: between the main menu and Online Arena neither of the two is recognized.
std::atomic<bool> g_old_court{false};

void CourtAtStart() {
  const bool real = !NbaFrontEndOnMainMenu() && !(NbaSessionInLobby() && NbaArenaStillThere());  // InMatch()
  g_old_court = NbaMatchOnScreen() && !real;
}

bool OnCourt() {
  if (!NbaMatchOnScreen()) {
    g_old_court = false;
    return false;
  }
  return !g_old_court.load() && !NbaFrontEndOnMainMenu();
}

}  // namespace

void NbaQuickMatchStart() {
  {
    std::lock_guard<std::mutex> guard(g_join_lock);
    g_join.clear();
  }
  CourtAtStart();
  g_quick_new = true;
  g_quick_until = ClockMs() + 150000;
  REXLOG_INFO("quick match: going in by itself");
}

// While this is true the game is walking through menus: friends.cpp covers it so it is not seen.
bool NbaQuickMatchBusy() {
  return ClockMs() < g_quick_until.load() && !g_searching.load() && !OnCourt();
}

void NbaQuickMatchStop() {
  if (ClockMs() < g_quick_until.exchange(0)) REXLOG_INFO("[DIAG] qm: stopped by friends panel");
}

// friends.cpp: the server already paired us with someone, the search ended. The game does not say (does not call cancel),
// and without this the next invite believed it was still searching: nothing was pressed and the other searched alone.
void NbaQuickMatchMatched() {
  if (ClockMs() < g_quick_until.exchange(0)) REXLOG_INFO("[DIAG] qm: stopped, server says already matched");
  g_searching = false;
}

// Invite to an Arena: goes to Online Arena like quick match, but does not search there.
void NbaArenaJoinStart(const std::string& blob) {
  {
    std::lock_guard<std::mutex> guard(g_join_lock);
    g_join = blob;
  }
  g_searching = false;
  CourtAtStart();
  g_quick_new = true;
  g_quick_until = ClockMs() + 150000;
  REXLOG_INFO("arena: going in by itself");
}

// Once per read of player one's controller; `bits` receives the buttons to hold.
void NbaQuickMatchPad(uint16_t& bits) {
  static int menu_done = 0, tries = 0, seen = 0, reads = 0;
  static uint16_t pressing = 0;
  static int64_t since = 0, rest_until = 0;
  static List list;
  static int64_t searched = 0, arena_since = 0;

  const bool on_menu = NbaFrontEndOnMainMenu();
  const bool on_court = OnCourt();
  if (on_menu || on_court) g_searching = false;

  const int64_t now = ClockMs();
  if (g_quick_new.exchange(false)) menu_done = tries = seen = reads = 0, rest_until = 0, arena_since = 0;
  if (now >= g_quick_until.load()) return;
  // Why nothing gets pressed: one line each time the state changes.
  {
    static std::string last;
    int current = -1, count = -1;
    const bool listed = Read(list, current, count);
    char state[200];
    std::snprintf(state, sizeof state, "searching %d court %d menu %d arena %d arena_now %d menu_done %d list %d %d/%d",
                  g_searching.load(), on_court, on_menu, NbaArenaStillThere(), NbaFrontEndArena(), menu_done, listed,
                  current, count);
    if (state != last) {
      REXLOG_INFO("[DIAG] qm: {}", state);
      last = state;
    }
  }
  if (reads > 0) {
    --reads;
    bits |= pressing;
    return;
  }
  // Already searching (or already playing): done, so nothing else is pressed afterwards.
  if (g_searching.load() || on_court) {
    g_quick_until = 0;
    return;
  }

  // Invite to an Arena: just stay in Online Arena for 2 s (NbaFrontEndArena expires earlier).
  if (NbaArenaStillThere()) {
    std::lock_guard<std::mutex> guard(g_join_lock);
    if (!g_join.empty()) {
      if (!arena_since) arena_since = now;
      if (now - arena_since < 2000) return;  // let the game finish setting up its own room
      NbaSessionInviteSet(g_join);
      g_join.clear();
      g_quick_until = 0;
      return;
    }
  } else {
    arena_since = 0;
  }

  // NbaArenaStillThere: NbaFrontEndArena expires while that screen just sits there.
  const int where = on_menu ? 1 : NbaArenaStillThere() ? 2 : 0;
  if (where != seen) seen = where, since = now;
  if (!where || now - since < 250 || now < rest_until) return;

  const auto press = [&](uint16_t button, int64_t rest) {
    pressing = button;
    reads = 4;
    rest_until = now + rest;
    bits |= button;
  };

  if (where == 1 && !menu_done) {
    int current = 0, count = 0;
    if (!Read(list, current, count)) {
      if (now - searched > 2000) searched = now, list = Find();
      if (!Read(list, current, count)) return;
    }
    if (count != 6) return;  // a submenu (Options): touch nothing there
    constexpr int kOnlineArena = 2;
    if (current != kOnlineArena) {
      press(current < kOnlineArena ? 0x0002 : 0x0001, 180);  // abajo : arriba
    } else {
      menu_done = 1;
      press(0x1000, 500);
      REXLOG_INFO("quick match: Online Arena");
    }
  } else if (where == 2) {
    // "Advance" and "Start Search". The screen may ignore it while loading: keep trying.
    // The game is in charge: once it says it is searching nothing else is pressed.
    if (++tries > 60) {
      g_quick_until = 0;
      return;
    }
    press(0x1000, 600);
    REXLOG_INFO("quick match: A on Online Arena");
  }
}

REX_EXTERN(__imp__sub_828AF390);
REX_HOOK_RAW(sub_828AF390) {  // InitiateQuickmatch
  g_searching = true;
  __imp__sub_828AF390(ctx, base);
}

REX_EXTERN(__imp__sub_828AF3C8);
REX_HOOK_RAW(sub_828AF3C8) {  // CancelQuickmatch
  g_searching = false;
  __imp__sub_828AF3C8(ctx, base);
}
