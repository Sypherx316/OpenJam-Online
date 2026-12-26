// NBA JAM: On Fire Edition - remember the rival's AI so it is not resent ("SYNC AI" screen).
//
// At the start of a match each console sends the other what its AI learned (REAL_AI, ~230 KB
// compressed). Here each PC keeps the last copy received from the other and, if the other announces the
// same one (CRC and size), uses the stored copy and tells it not to send it. Each PC keeps its own
// AI and its saved games are untouched. Against a game without this change the normal send happens.
//
// Exchange object (OSDK::RealAIDataExchange): +12 receive buffer (compressed data at
// +0x100000), +16 stream to the other, +20 size to send, +28 size announced by the other,
// +32 own CRC, +36 other's CRC.
// Messages [type u32]...: 0 = [CRC][size], 1 = "ready" (here it also carries the mark and the CRC already
// tengo), 2 = trozo, 3 = fin. Envio 0x8265BB98, recepcion 0x82661160, CRC 0x8238DDA0.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include "nbajam_ofe_init.h"  // REX_LOAD_U32, REX_CALL_INDIRECT_FUNC

extern "C" REX_FUNC(sub_8238DDA0);
extern "C" REX_FUNC(__imp__sub_8265BB98);
extern "C" REX_FUNC(__imp__sub_82661160);

#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned long __stdcall GetModuleFileNameW(void*, wchar_t*,
                                                                            unsigned long);
#endif

namespace {

constexpr uint32_t kMagic = 0x4F4A4941;  // 'OJIA'
constexpr uint32_t kDataOffset = 0x100000;
constexpr uint32_t kMaxSize = 0x100000;
constexpr size_t kKeep = 8;  // copies kept

// Exchange in which the other's AI is already at hand (0 = none).
std::atomic<uint32_t> g_have_peer{0};

std::filesystem::path CacheDir() {
#ifdef _WIN32
  wchar_t exe[1024];
  const unsigned long n = GetModuleFileNameW(nullptr, exe, 1024);
  if (n > 0 && n < 1024) return std::filesystem::path(exe).parent_path() / "ia_rival";
#endif
  return "ia_rival";
}

std::filesystem::path CacheFile(uint32_t crc, uint32_t size) {
  char name[32];
  std::snprintf(name, sizeof(name), "%08x_%u.bin", crc, size);
  return CacheDir() / name;
}

// CRC with the game's own function, without altering the caller's registers.
uint32_t GameCrc(PPCContext& ctx, uint8_t* base, uint32_t data, uint32_t size) {
  const PPCContext saved = ctx;
  ctx.r3.u64 = data;
  ctx.r4.u64 = size;
  ctx.r5.s64 = -1;
  ctx.r6.u64 = 1;
  sub_8238DDA0(ctx, base);
  const uint32_t crc = ctx.r3.u32;
  ctx = saved;
  return crc;
}

// Puts the stored copy in the receive buffer. Only valid if the game's CRC matches.
bool LoadPeer(PPCContext& ctx, uint8_t* base, uint32_t exchange, uint32_t crc, uint32_t size) {
  const uint32_t buffer = REX_LOAD_U32(exchange + 12);
  if (!buffer || !crc || !size || size > kMaxSize) return false;
  std::ifstream file(CacheFile(crc, size), std::ios::binary);
  if (!file) return false;
  std::vector<char> data(size);
  if (!file.read(data.data(), size)) return false;
  std::copy(data.begin(), data.end(), reinterpret_cast<char*>(base + buffer + kDataOffset));
  return GameCrc(ctx, base, buffer + kDataOffset, size) == crc;
}

void SavePeer(PPCContext& ctx, uint8_t* base, uint32_t exchange) {
  const uint32_t buffer = REX_LOAD_U32(exchange + 12);
  const uint32_t size = REX_LOAD_U32(exchange + 28);
  const uint32_t crc = REX_LOAD_U32(exchange + 36);
  if (!buffer || !crc || !size || size > kMaxSize) return;
  // if it did not arrive complete (or the game skipped the send because they were equal) it is not saved
  if (GameCrc(ctx, base, buffer + kDataOffset, size) != crc) return;

  std::error_code error;
  std::filesystem::create_directories(CacheDir(), error);
  const auto target = CacheFile(crc, size);
  auto partial = target;
  partial += ".tmp";
  {
    std::ofstream file(partial, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(base + buffer + kDataOffset), size);
    if (!file) return;
  }
  std::filesystem::rename(partial, target, error);
  if (error) return;


  std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> old;
  for (const auto& entry : std::filesystem::directory_iterator(CacheDir(), error)) {
    old.emplace_back(entry.last_write_time(error), entry.path());
  }
  std::sort(old.begin(), old.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  for (size_t i = kKeep; i < old.size(); ++i) std::filesystem::remove(old[i].second, error);
}

}  // namespace

// Message send. Only changes "ready" (type 1) when the other's AI is already at hand.
REX_HOOK_RAW(sub_8265BB98) {
  const uint32_t exchange = ctx.r3.u32;
  const uint32_t stream = REX_LOAD_U32(exchange + 16);
  if (ctx.r4.u32 != 1 || !stream || g_have_peer.load() != exchange) {
    __imp__sub_8265BB98(ctx, base);
    return;
  }
  const uint32_t peer_crc = REX_LOAD_U32(exchange + 36);
  const uint32_t send = REX_LOAD_U32(REX_LOAD_U32(stream) + 4);
  const uint32_t old_sp = ctx.r1.u32;
  const uint32_t new_sp = old_sp - 256;
  const uint32_t message = new_sp + 128;
  REX_STORE_U32(new_sp, old_sp);
  REX_STORE_U32(message + 0, 1);
  REX_STORE_U32(message + 4, kMagic);
  REX_STORE_U32(message + 8, peer_crc);
  ctx.r1.u64 = new_sp;
  ctx.r3.u64 = stream;
  ctx.r4.u64 = message;
  ctx.r5.u64 = 12;
  REX_CALL_INDIRECT_FUNC(send);  // r3 = send result, like the original function
  ctx.r1.u64 = old_sp;
}

// Reception of a message from the other.
REX_HOOK_RAW(sub_82661160) {
  const uint32_t exchange = ctx.r3.u32;
  const uint32_t message = ctx.r5.u32;
  const uint32_t type = REX_LOAD_U32(message);

  if (type == 3 && g_have_peer.load() != exchange) SavePeer(ctx, base, exchange);

  // Before the original: on return, the state machine (+54/+55) can already continue.
  if (type == 0) {
    const bool have = LoadPeer(ctx, base, exchange, REX_LOAD_U32(message + 4),
                               REX_LOAD_U32(message + 8));
    g_have_peer.store(have ? exchange : 0);

  } else if (type == 1 && REX_LOAD_U32(message + 4) == kMagic) {
    const uint32_t peer_has_crc = REX_LOAD_U32(message + 8);
    if (peer_has_crc != 0 && peer_has_crc == REX_LOAD_U32(exchange + 32)) {
      REX_STORE_U32(exchange + 20, 0);  // tamano a enviar 0: pasa directo a "fin"

    }
  }

  __imp__sub_82661160(ctx, base);
}
