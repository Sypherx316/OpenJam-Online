/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include "xam/app/xam_apps.h"
#include <rex/logging/log_category.h>
#include "xam/categories.h"
#include <rex/kernel/heap.h>
#include <rex/platform/thread.h>
#include <rex/xam/achievement_manager.h>
#include <rex/xam/app_manager.h>
#include <rex/xam/title_lifecycle.h>
#include "xam/stub_log.h"

#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <random>
#include <vector>

#include "xam/online/live_api.h"
#include "xam/online/online_config.h"

namespace rex {
namespace xam {

using namespace rex::kernel;
namespace apps {
using namespace rex::kernel;

namespace {

// ---- State of the online mode sessions ------------------------------------------------
// The game keeps the session object in its own memory; here we only remember the id (XNKID) that
// belongs to each pointer in order to talk to the server.
struct OnlineSession {
  std::string id;
};
std::mutex g_sessions_mutex;
std::map<u32, OnlineSession> g_sessions;

void PutBE32(u8* p, u32 v) {
  p[0] = static_cast<u8>(v >> 24);
  p[1] = static_cast<u8>(v >> 16);
  p[2] = static_cast<u8>(v >> 8);
  p[3] = static_cast<u8>(v);
}
void PutBE64(u8* p, u64 v) {
  PutBE32(p, static_cast<u32>(v >> 32));
  PutBE32(p + 4, static_cast<u32>(v));
}
u64 GetBE64(const u8* p) {
  u64 v = 0;
  for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
  return v;
}
u32 GetBE32(const u8* p) {
  return (u32{p[0]} << 24) | (u32{p[1]} << 16) | (u32{p[2]} << 8) | u32{p[3]};
}

// XUID of local player n in the list: controller 2 has its own if there is a gamertag2.
template <class Membase>
u64 LocalXuid(const Membase& membase, u32 user_index_array, u32 n) {
  const auto& cfg = online::GetOnlineConfig();
  if (user_index_array &&
      GetBE32(membase.template TranslateVirtual<const u8*>(user_index_array) + n * 4) == 1) {
    return (cfg.xuid & ~(3ull << 54)) | (1ull << 54);  // guest, as in xam_user.cpp
  }
  return cfg.xuid;
}

u64 Random64() {
  static std::mutex m;
  static std::mt19937_64 rng{std::random_device{}()};
  std::lock_guard<std::mutex> lock(m);
  return rng();
}

// The pointer reaching Join/Leave may be the object's one plus a small offset.
bool FindSession(u32 ptr, OnlineSession& out) {
  std::lock_guard<std::mutex> lock(g_sessions_mutex);
  auto it = g_sessions.upper_bound(ptr);
  if (it == g_sessions.begin() || ptr - std::prev(it)->first >= 0x400) {
    REXXAM_WARN("Online: session {:08X} is not registered ({} known)", ptr,
                g_sessions.size());
    return false;
  }
  --it;
  out = it->second;
  return true;
}

}  // namespace

XGIApp::XGIApp(const XAMKernelInterfaces& title, rex::xam::IAchievementManager& achievements)
    : rex::xam::XAMApplet(title, 0xFB), achievements_(achievements) {}

kernel::X_HRESULT XGIApp::DispatchMessageSync(u32 message, u32 buffer_ptr, u32 buffer_length) {
  switch (message) {
    case 0x000B0006: {
      REX_ASSERT(!buffer_length || buffer_length == 24);
      struct {
        be_u32 user_index;
        u8 pad_04[12];
        be_u32 context_id;
        be_u32 context_value;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 24);
      u32 user_index = args->user_index;
      u32 context_id = args->context_id;
      u32 context_value = args->context_value;
      REXXAM_DEBUG("XGIUserSetContextEx({:08X}, {:08X}, {:08X})", user_index, context_id,
                   context_value);
      return kernel::X_E_SUCCESS;
    }
    case 0x000B0007: {
      struct {
        be_u32 user_index;
        u8 pad_04[12];
        be_u32 property_id;
        be_u32 value_size;
        be_u32 value_ptr;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 28);
      u32 user_index = args->user_index;
      u32 property_id = args->property_id;
      u32 value_size = args->value_size;
      u32 value_ptr = args->value_ptr;
      REXXAM_DEBUG("XGIUserSetPropertyEx({:08X}, {:08X}, {}, {:08X})", user_index, property_id,
                   value_size, value_ptr);
      return kernel::X_E_SUCCESS;
    }
    case 0x000B0008: {
      struct {
        be_u32 count;
        be_u32 achievements_ptr;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 8);
      u32 raw0 = buffer_length >= 4 ? u32{args->count} : 0;
      u32 raw4 = buffer_length >= 8 ? u32{args->achievements_ptr} : 0;
      REXXAM_DEBUG("XGIUserWriteAchievements called: buf_len={} raw[0]={:08X} raw[4]={:08X}",
                   buffer_length, raw0, raw4);

      REX_ASSERT(!buffer_length || buffer_length == 8);
      u32 achievement_count = raw0;
      u32 achievements_ptr = raw4;

      struct Entry {
        be_u32 user_index;
        be_u32 id;
      };
      REX_STATIC_ASSERT_SIZE(Entry, 8);
      static_assert(offsetof(Entry, id) == 4);
      constexpr u32 kMaxAchievements = 1000;

      if (achievements_ptr && achievement_count > 0) {
        if (achievement_count > kMaxAchievements) {
          REXXAM_WARN("XGIUserWriteAchievements: count={} unreasonable, ignoring",
                      achievement_count);
          return kernel::X_E_FAIL;
        }
        u32 span_end = achievements_ptr + achievement_count * sizeof(Entry) - 1;
        if (!title_.heap.IsAddressMapped(achievements_ptr) ||
            !title_.heap.IsAddressMapped(span_end)) {
          REXXAM_WARN("XGIUserWriteAchievements: ptr {:08X} OOB", achievements_ptr);
          return kernel::X_E_FAIL;
        }
        const auto* entries = membase_.TranslateVirtual<const Entry*>(achievements_ptr);
        for (u32 i = 0; i < achievement_count; ++i) {
          u32 id = entries[i].id;
          REXXAM_DEBUG("XGIUserWriteAchievements: id={} ({})", id, i);
          (void)achievements_.UnlockAchievement(id, rex::xam::AchievementNotification::kShow);
        }
      } else {
        REXXAM_DEBUG("XGIUserWriteAchievements: skipped (count={} ptr={:08X})", achievement_count,
                     achievements_ptr);
      }
      return kernel::X_E_SUCCESS;
    }
    case 0x000B0010: {
      REX_ASSERT(!buffer_length || buffer_length == 28);
      struct {
        be_u32 session_ptr;
        be_u32 flags;
        be_u32 num_slots_public;
        be_u32 num_slots_private;
        be_u32 user_xuid;
        be_u32 session_info_ptr;
        be_u32 nonce_ptr;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 28);
      u32 session_ptr = args->session_ptr;
      u32 flags = args->flags;
      u32 num_slots_public = args->num_slots_public;
      u32 num_slots_private = args->num_slots_private;
      u32 user_xuid = args->user_xuid;
      u32 session_info_ptr = args->session_info_ptr;
      u32 nonce_ptr = args->nonce_ptr;

      REXXAM_DEBUG(
          "XGISessionCreate({:08X}, {:08X}, {}, {}, {:08X}, {:08X}, "
          "{:08X})",
          session_ptr, flags, num_slots_public, num_slots_private, user_xuid, session_info_ptr,
          nonce_ptr);

      if (online::LiveApi::Enabled()) {
        const bool host = (flags & 0x1) != 0;  // XSESSION_CREATE_HOST
        std::string session_id;
        if (session_info_ptr) {
          u8* info = membase_.TranslateVirtual<u8*>(session_info_ptr);
          if (host) {
            // XSESSION_INFO = XNKID(8) + XNADDR(36) + XNKEY(16). The XNKID of a system
            // session starts with 0xAE (Xenia does it so and the server expects it).
            const u64 key_id = (u64{0xAE} << 56) | (Random64() & 0x00FFFFFFFFFFFFFFull);
            PutBE64(info, key_id);
            const auto& id = online::GetHostNetIdentity();
            const auto& cfg = online::GetOnlineConfig();
            std::memset(info + 8, 0, 36);
            std::memcpy(info + 8, &id.ip_net, 4);        // ina (network order)
            std::memcpy(info + 12, &id.ip_net, 4);       // inaOnline
            info[16] = static_cast<u8>(cfg.api_port >> 8);  // wPortOnline (network order)
            info[17] = static_cast<u8>(cfg.api_port);
            std::memcpy(info + 18, id.mac, 6);           // abEnet
            PutBE64(info + 44, Random64());              // XNKEY
            PutBE64(info + 52, Random64());
          }
          session_id = online::LiveApi::SessionIdFromBytes(info);
        }
        if (nonce_ptr && host) {
          PutBE64(membase_.TranslateVirtual<u8*>(nonce_ptr), Random64());
        }
        if (!session_id.empty()) {
          {
            std::lock_guard<std::mutex> lock(g_sessions_mutex);
            g_sessions[session_ptr] = OnlineSession{session_id};
          }
          online::SessionInfo s;
          s.session_id = session_id;
          s.flags = flags;
          s.public_slots = num_slots_public;
          s.private_slots = num_slots_private;
          s.user_index = user_xuid;
          online::LiveApi::CreateSession(s);
        }
      }
      return kernel::X_E_SUCCESS;
    }
    case 0x000B0011: {
      REX_ASSERT(!buffer_length || buffer_length == 16);

#pragma pack(push, 4)
      struct {
        be_u32 obj_ptr;
        be_u32 flags;
        be_u64 session_nonce;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
#pragma pack(pop)
      REX_STATIC_ASSERT_SIZE(decltype(*args), 16);
      u32 obj_ptr = args->obj_ptr;
      u32 flags = args->flags;
      u64 session_nonce = args->session_nonce;

      REXXAM_DEBUG("XGISessionDelete({:08X}, {:08X}, {:016X})", obj_ptr, flags, session_nonce);

      if (online::LiveApi::Enabled()) {
        OnlineSession found;
        if (FindSession(obj_ptr, found)) {
          online::LiveApi::Delete(found.id);
          std::lock_guard<std::mutex> lock(g_sessions_mutex);
          auto it = g_sessions.upper_bound(obj_ptr);
          if (it != g_sessions.begin()) g_sessions.erase(--it);
        }
      }

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0012: {
      REX_ASSERT(!buffer_length || buffer_length == 20);
      struct {
        be_u32 session_ptr;
        be_u32 user_count;
        be_u32 xuid_array_ptr;
        be_u32 user_index_array;
        be_u32 private_slots_array;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 20);
      u32 session_ptr = args->session_ptr;
      u32 user_count = args->user_count;
      u32 xuid_array_ptr = args->xuid_array_ptr;
      u32 user_index_array = args->user_index_array;
      u32 private_slots_array = args->private_slots_array;
      bool is_local = xuid_array_ptr == 0;

      REXXAM_DEBUG("{}({:08X}, {}, {}, {:08X}, {:08X})",
                   is_local ? "XGISessionJoinLocal" : "XGISessionJoinRemote", session_ptr,
                   user_count, xuid_array_ptr, user_index_array, private_slots_array);

      if (online::LiveApi::Enabled() && user_count && user_count <= 64) {
        OnlineSession found;
        if (FindSession(session_ptr, found)) {
          std::vector<u64> xuids;
          std::vector<bool> priv;
          for (u32 i = 0; i < user_count; ++i) {
            if (is_local) {
              xuids.push_back(LocalXuid(membase_, user_index_array, i));
            } else {
              xuids.push_back(GetBE64(membase_.TranslateVirtual<const u8*>(xuid_array_ptr) + i * 8));
            }
            priv.push_back(private_slots_array
                               ? GetBE32(membase_.TranslateVirtual<const u8*>(private_slots_array) +
                                         i * 4) != 0
                               : false);
          }
          online::LiveApi::Join(found.id, xuids, priv);
        }
      }
      return kernel::X_E_SUCCESS;
    }
    case 0x000B0013: {
      // XGISessionLeaveLocal / XGISessionLeaveRemote (same format as Join, without private slots).
      struct {
        be_u32 session_ptr;
        be_u32 user_count;
        be_u32 xuid_array_ptr;
        be_u32 user_index_array;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      u32 session_ptr = args->session_ptr;
      u32 user_count = args->user_count;
      u32 xuid_array_ptr = args->xuid_array_ptr;
      bool is_local = xuid_array_ptr == 0;
      REXXAM_DEBUG("{}({:08X}, {}, {:08X})", is_local ? "XGISessionLeaveLocal" : "XGISessionLeaveRemote",
                   session_ptr, user_count, xuid_array_ptr);
      if (online::LiveApi::Enabled() && user_count && user_count <= 64) {
        OnlineSession found;
        if (FindSession(session_ptr, found)) {
          std::vector<u64> xuids;
          for (u32 i = 0; i < user_count; ++i) {
            xuids.push_back(is_local ? LocalXuid(membase_, args->user_index_array, i)
                                     : GetBE64(membase_.TranslateVirtual<const u8*>(xuid_array_ptr) +
                                               i * 8));
          }
          online::LiveApi::Leave(found.id, xuids);
        }
      }
      return kernel::X_E_SUCCESS;
    }
    case 0x000B0014: {
      REX_ASSERT(!buffer_length || buffer_length == 16);

#pragma pack(push, 4)
      struct {
        be_u32 obj_ptr;
        be_u32 flags;
        be_u64 session_nonce;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
#pragma pack(pop)
      REX_STATIC_ASSERT_SIZE(decltype(*args), 16);
      u32 obj_ptr = args->obj_ptr;
      u32 flags = args->flags;
      u64 session_nonce = args->session_nonce;

      REXXAM_DEBUG("XSessionStart({:08X}, {:08X}, {:016X})", obj_ptr, flags, session_nonce);

      return kernel::X_STATUS_SUCCESS;
    }
    case 0x000B0015: {
      REX_ASSERT(!buffer_length || buffer_length == 16);

#pragma pack(push, 4)
      struct {
        be_u32 obj_ptr;
        be_u32 flags;
        be_u64 session_nonce;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
#pragma pack(pop)
      REX_STATIC_ASSERT_SIZE(decltype(*args), 16);
      u32 obj_ptr = args->obj_ptr;
      u32 flags = args->flags;
      u64 session_nonce = args->session_nonce;

      REXXAM_DEBUG("XSessionEnd({:08X}, {:08X}, {:016X})", obj_ptr, flags, session_nonce);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0016: {
      REX_ASSERT(!buffer_length || buffer_length == 32);

      struct {
        be_u32 proc_index;
        be_u32 user_index;
        be_u32 num_results;
        be_u16 num_props;
        be_u16 num_ctx;
        be_u32 props_ptr;
        be_u32 ctx_ptr;
        be_u32 results_buffer_size;
        be_u32 search_results_ptr;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 32);
      u32 proc_index = args->proc_index;
      u32 user_index = args->user_index;
      u32 num_results = args->num_results;
      u16 num_props = args->num_props;
      u16 num_ctx = args->num_ctx;
      u32 props_ptr = args->props_ptr;
      u32 ctx_ptr = args->ctx_ptr;
      u32 results_buffer_size = args->results_buffer_size;
      u32 search_results_ptr = args->search_results_ptr;

      REXXAM_DEBUG("XSessionSearch({}, {}, {}, {}, {}, {:08X}, {:08X}, {}, {:08X})", proc_index,
                   user_index, num_results, num_props, num_ctx, props_ptr, ctx_ptr,
                   results_buffer_size, search_results_ptr);
      return kernel::X_E_SUCCESS;
    }
    case 0x000B0018: {
      REX_ASSERT(!buffer_length || buffer_length == 16);

      struct {
        be_u32 obj_ptr;
        be_u32 flags;
        be_u32 max_public_slots;
        be_u16 max_private_slots;
        u8 pad_0e[2];
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 16);
      u32 obj_ptr = args->obj_ptr;
      u32 flags = args->flags;
      u32 max_public_slots = args->max_public_slots;
      u16 max_private_slots = args->max_private_slots;

      REXXAM_DEBUG("XSessionModify({:08X}, {:08X}, {:08X}, {:08X})", obj_ptr, flags,
                   max_public_slots, max_private_slots);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B001C: {
      REX_ASSERT(!buffer_length || buffer_length == 36);

      struct {
        be_u32 proc_index;
        be_u32 user_index;
        be_u32 num_results;
        be_u16 num_props;
        be_u16 num_ctx;
        be_u32 props_ptr;
        be_u32 ctx_ptr;
        be_u32 results_buffer_size;
        be_u32 search_results_ptr;
        be_u32 num_users;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 36);
      u32 proc_index = args->proc_index;
      u32 user_index = args->user_index;
      u32 num_results = args->num_results;
      u16 num_props = args->num_props;
      u16 num_ctx = args->num_ctx;
      u32 props_ptr = args->props_ptr;
      u32 ctx_ptr = args->ctx_ptr;
      u32 results_buffer_size = args->results_buffer_size;
      u32 search_results_ptr = args->search_results_ptr;
      u32 num_users = args->num_users;

      REXXAM_DEBUG("XSessionSearchEx({}, {}, {}, {}, {}, {:08X}, {:08X}, {}, {:08X}, {})",
                   proc_index, user_index, num_results, num_props, num_ctx, props_ptr, ctx_ptr,
                   results_buffer_size, search_results_ptr, num_users);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B001D: {
      REX_ASSERT(!buffer_length || buffer_length == 24);

      struct {
        be_u32 obj_ptr;
        be_u32 details_buffer_size;
        be_u32 session_details_ptr;
        be_u32 reserved1;
        be_u32 reserved2;
        be_u32 reserved3;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 24);
      u32 obj_ptr = args->obj_ptr;
      u32 details_buffer_size = args->details_buffer_size;
      u32 session_details_ptr = args->session_details_ptr;
      u32 reserved1 = args->reserved1;
      u32 reserved2 = args->reserved2;
      u32 reserved3 = args->reserved3;

      REXXAM_DEBUG("XSessionGetDetails({:08X}, {}, {:08X}, {}, {}, {})", obj_ptr,
                   details_buffer_size, session_details_ptr, reserved1, reserved2, reserved3);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B001E: {
      REX_ASSERT(!buffer_length || buffer_length == 24);

      struct {
        be_u32 obj_ptr;
        be_u32 session_info_ptr;
        be_u32 user_index;
        be_u32 reserved1;
        be_u32 reserved2;
        be_u32 reserved3;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 24);
      u32 obj_ptr = args->obj_ptr;
      u32 session_info_ptr = args->session_info_ptr;
      u32 user_index = args->user_index;
      u32 reserved1 = args->reserved1;
      u32 reserved2 = args->reserved2;
      u32 reserved3 = args->reserved3;

      REXXAM_DEBUG("XSessionMigrateHost({:08X}, {:08X}, {}, {}, {}, {})", obj_ptr, session_info_ptr,
                   user_index, reserved1, reserved2, reserved3);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0019: {
      REX_ASSERT(!buffer_length || buffer_length == 8);

      struct {
        be_u32 user_index;
        be_u32 session_info_ptr;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 8);
      u32 user_index = args->user_index;
      u32 session_info_ptr = args->session_info_ptr;

      REX_XAM_STUB("XSessionGetInvitationData({}, {:08X})", user_index, session_info_ptr);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B001A: {
      REX_ASSERT(!buffer_length || buffer_length == 28);

#pragma pack(push, 4)
      struct {
        be_u32 obj_ptr;
        be_u32 flags;
        be_u64 session_nonce;
        be_u32 session_duration_sec;
        be_u32 results_buffer_size;
        be_u32 results_ptr;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
#pragma pack(pop)
      REX_STATIC_ASSERT_SIZE(decltype(*args), 28);
      u32 obj_ptr = args->obj_ptr;
      u32 flags = args->flags;
      u64 session_nonce = args->session_nonce;
      u32 session_duration_sec = args->session_duration_sec;
      u32 results_buffer_size = args->results_buffer_size;
      u32 results_ptr = args->results_ptr;

      REXXAM_DEBUG("XSessionArbitrationRegister({:08X}, {:08X}, {:016X}, {:08X}, {:08X}, {:08X})",
                   obj_ptr, flags, session_nonce, session_duration_sec, results_buffer_size,
                   results_ptr);

      if (online::LiveApi::Enabled() && results_ptr) {
        OnlineSession found;
        std::vector<online::Registrant> regs;
        if (FindSession(obj_ptr, found)) {
          online::LiveApi::GetArbitration(found.id, regs);
        }
        // XSESSION_REGISTRATION_RESULTS { DWORD count; XSESSION_REGISTRANT* registrants; } y,
        // per registrant (24 bytes): { u64 machineId; u32 trust; u32 numUsers; XUID* users; pad }.
        // Everything is left inside the same buffer: header, registrants and then the XUIDs.
        u32 needed = 8;
        for (const auto& r : regs) needed += 24 + static_cast<u32>(r.xuids.size()) * 8;
        if (results_buffer_size == 0 || needed <= results_buffer_size) {
          u8* out = membase_.TranslateVirtual<u8*>(results_ptr);
          std::memset(out, 0, needed);
          PutBE32(out, static_cast<u32>(regs.size()));
          PutBE32(out + 4, regs.empty() ? 0 : results_ptr + 8);
          u32 users_at = 8 + static_cast<u32>(regs.size()) * 24;
          for (size_t i = 0; i < regs.size(); ++i) {
            u8* rp = out + 8 + i * 24;
            PutBE64(rp, regs[i].machine_id);
            PutBE32(rp + 8, 0);  // bTrustworthiness
            PutBE32(rp + 12, static_cast<u32>(regs[i].xuids.size()));
            PutBE32(rp + 16, results_ptr + users_at);
            for (u64 x : regs[i].xuids) {
              PutBE64(out + users_at, x);
              users_at += 8;
            }
          }
          REXXAM_INFO("Online arbitration: {} machines written to {:08X}", regs.size(), results_ptr);
        } else {
          REXXAM_WARN("Online arbitration: {}-byte buffer is too small ({} needed)",
                      results_buffer_size, needed);
        }
      }

      return kernel::X_E_SUCCESS;
    }
    case 0x000B001B: {
      REX_ASSERT(!buffer_length || buffer_length == 32);

      struct {
        be_u32 user_index;
        be_u32 num_session_ids;
        be_u32 session_ids_ptr;
        be_u32 results_buffer_size;
        be_u32 search_results_ptr;
        be_u32 reserved1;
        be_u32 reserved2;
        be_u32 reserved3;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 32);
      u32 user_index = args->user_index;
      u32 num_session_ids = args->num_session_ids;
      u32 session_ids_ptr = args->session_ids_ptr;
      u32 results_buffer_size = args->results_buffer_size;
      u32 search_results_ptr = args->search_results_ptr;
      u32 reserved1 = args->reserved1;
      u32 reserved2 = args->reserved2;
      u32 reserved3 = args->reserved3;

      REXXAM_DEBUG("XSessionSearchByID({}, {:08X}, {:08X}, {:08X}, {:08X}, {}, {}, {})", user_index,
                   num_session_ids, session_ids_ptr, results_buffer_size, search_results_ptr,
                   reserved1, reserved2, reserved3);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B001F: {
      REX_ASSERT(!buffer_length || buffer_length == 24);

      struct {
        be_u32 obj_ptr;
        be_u32 array_count;
        be_u32 xuid_array_ptr;
        be_u32 reserved1;
        be_u32 reserved2;
        be_u32 reserved3;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 24);
      u32 obj_ptr = args->obj_ptr;
      u32 array_count = args->array_count;
      u32 xuid_array_ptr = args->xuid_array_ptr;
      u32 reserved1 = args->reserved1;
      u32 reserved2 = args->reserved2;
      u32 reserved3 = args->reserved3;

      REXXAM_DEBUG("XSessionModifySkill({:08X}, {}, {:08X}, {}, {}, {})", obj_ptr, array_count,
                   xuid_array_ptr, reserved1, reserved2, reserved3);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0020: {
      REX_ASSERT(!buffer_length || buffer_length == 8);

      struct {
        be_u32 user_index;
        be_u32 view_id;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 8);
      u32 user_index = args->user_index;
      u32 view_id = args->view_id;

      REXXAM_DEBUG("XUserResetStatsView({:08X}, {})", user_index, view_id);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0021: {
      REX_ASSERT(!buffer_length || buffer_length == 28);

      struct {
        be_u32 title_id;
        be_u32 xuids_count;
        be_u32 xuids_ptr;
        be_u32 specs_count;
        be_u32 specs_ptr;
        be_u32 results_size;
        be_u32 results_ptr;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 28);
      u32 title_id = args->title_id;
      u32 xuids_count = args->xuids_count;
      u32 xuids_ptr = args->xuids_ptr;
      u32 specs_count = args->specs_count;
      u32 specs_ptr = args->specs_ptr;
      u32 results_size = args->results_size;
      u32 results_ptr = args->results_ptr;

      REXXAM_DEBUG("XUserReadStats({}, {}, {:08X}, {}, {:08X}, {}, {:08X})", title_id, xuids_count,
                   xuids_ptr, specs_count, specs_ptr, results_size, results_ptr);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0025: {
      REX_ASSERT(!buffer_length || buffer_length == 20);

#pragma pack(push, 4)
      struct {
        be_u32 obj_ptr;
        be_u64 xuid;
        be_u32 num_views;
        be_u32 views_ptr;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
#pragma pack(pop)
      REX_STATIC_ASSERT_SIZE(decltype(*args), 20);
      u32 obj_ptr = args->obj_ptr;
      u64 xuid = args->xuid;
      u32 num_views = args->num_views;
      u32 views_ptr = args->views_ptr;

      REXXAM_DEBUG("XSessionWriteStats({:08X}, {:016X}, {:08X}, {:08X})", obj_ptr, xuid, num_views,
                   views_ptr);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0026: {
      REX_ASSERT(!buffer_length || buffer_length == 20);

#pragma pack(push, 4)
      struct {
        be_u32 obj_ptr;
        be_u64 xuid;
        be_u32 num_views;
        be_u32 views_ptr;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
#pragma pack(pop)
      REX_STATIC_ASSERT_SIZE(decltype(*args), 20);
      u32 obj_ptr = args->obj_ptr;
      u64 xuid = args->xuid;
      u32 num_views = args->num_views;
      u32 views_ptr = args->views_ptr;

      REXXAM_DEBUG("XSessionFlushStats({:08X}, {:016X}, {:08X}, {:08X})", obj_ptr, xuid, num_views,
                   views_ptr);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0036: {
      // The message carries no buffer.
      REX_XAM_STUB("XInvalidateGamerTileCache");
      return kernel::X_E_FAIL;
    }
    case 0x000B003D: {
      REX_ASSERT(!buffer_length || buffer_length == 16);

      struct {
        be_u32 user_index;
        be_u32 anid_buffer_size;
        be_u32 anid_buffer_ptr;
        be_u32 block;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 16);
      u32 user_index = args->user_index;
      u32 anid_buffer_size = args->anid_buffer_size;
      u32 anid_buffer_ptr = args->anid_buffer_ptr;
      u32 block = args->block;

      REXXAM_DEBUG("XUserGetANID({:08X}, {:08X}, {:08X}, {:08X})", user_index, anid_buffer_size,
                   anid_buffer_ptr, block);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0041: {
      REX_ASSERT(!buffer_length || buffer_length == 32);
      struct {
        be_u32 user_index;
        u8 pad_04[12];
        be_u32 context_ptr;
        u8 pad_14[12];
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 32);
      struct Context {
        be_u32 id;
        be_u32 value;
      };
      REX_STATIC_ASSERT_SIZE(Context, 8);
      u32 user_index = args->user_index;
      u32 context_ptr = args->context_ptr;
      auto* context = context_ptr ? membase_.TranslateVirtual<Context*>(context_ptr) : nullptr;
      u32 context_id = context ? u32{context->id} : 0;
      REXXAM_DEBUG("XGIUserGetContext({:08X}, {:08X}, {:08X}))", user_index, context_ptr,
                   context_id);
      u32 value = 0;
      if (context) {
        context->value = value;
      }
      return kernel::X_E_FAIL;
    }
    case 0x000B0060: {
      REX_ASSERT(!buffer_length || buffer_length == 32);

      struct {
        be_u32 user_index;
        be_u32 num_session_ids;
        be_u32 session_ids_ptr;
        be_u32 results_buffer_size;
        be_u32 search_results_ptr;
        be_u32 reserved1;
        be_u32 reserved2;
        be_u32 reserved3;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 32);
      u32 user_index = args->user_index;
      u32 num_session_ids = args->num_session_ids;
      u32 session_ids_ptr = args->session_ids_ptr;
      u32 results_buffer_size = args->results_buffer_size;
      u32 search_results_ptr = args->search_results_ptr;
      u32 reserved1 = args->reserved1;
      u32 reserved2 = args->reserved2;
      u32 reserved3 = args->reserved3;

      REXXAM_DEBUG("XSessionSearchByIds({:08X}, {:08X}, {:08X}, {:08X}, {:08X}, {}, {}, {})",
                   user_index, num_session_ids, session_ids_ptr, results_buffer_size,
                   search_results_ptr, reserved1, reserved2, reserved3);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0065: {
      REX_ASSERT(!buffer_length || buffer_length == 52);

      struct {
        be_u32 proc_index;
        be_u32 user_index;
        be_u32 num_results;
        be_u16 num_weighted_properties;
        be_u16 num_weighted_contexts;
        be_u32 weighted_search_properties_ptr;
        be_u32 weighted_search_contexts_ptr;
        be_u16 num_props;
        be_u16 num_ctx;
        be_u32 non_weighted_search_properties_ptr;
        be_u32 non_weighted_search_contexts_ptr;
        be_u32 results_buffer_size;
        be_u32 search_results_ptr;
        be_u32 num_users;
        be_u32 weighted_search;
      }* args = membase_.TranslateVirtual<decltype(args)>(buffer_ptr);
      REX_STATIC_ASSERT_SIZE(decltype(*args), 52);
      u32 proc_index = args->proc_index;
      u32 user_index = args->user_index;
      u32 num_results = args->num_results;
      u16 num_weighted_properties = args->num_weighted_properties;
      u16 num_weighted_contexts = args->num_weighted_contexts;
      u32 weighted_search_properties_ptr = args->weighted_search_properties_ptr;
      u32 weighted_search_contexts_ptr = args->weighted_search_contexts_ptr;
      u16 num_props = args->num_props;
      u16 num_ctx = args->num_ctx;
      u32 non_weighted_search_properties_ptr = args->non_weighted_search_properties_ptr;
      u32 non_weighted_search_contexts_ptr = args->non_weighted_search_contexts_ptr;
      u32 results_buffer_size = args->results_buffer_size;
      u32 search_results_ptr = args->search_results_ptr;
      u32 num_users = args->num_users;
      u32 weighted_search = args->weighted_search;

      REXXAM_DEBUG(
          "XSessionSearchWeighted({:08X}, {:08X}, {:08X}, {}, {}, {:08X}, {:08X}, {}, {}, {:08X}, "
          "{:08X}, {:08X}, {:08X}, {:08X}, {:08X})",
          proc_index, user_index, num_results, num_weighted_properties, num_weighted_contexts,
          weighted_search_properties_ptr, weighted_search_contexts_ptr, num_props, num_ctx,
          non_weighted_search_properties_ptr, non_weighted_search_contexts_ptr, results_buffer_size,
          search_results_ptr, num_users, weighted_search);

      return kernel::X_E_SUCCESS;
    }
    case 0x000B0071: {
      REX_XAM_STUB("XGI 0x000B0071");
      return kernel::X_E_SUCCESS;
    }
    default:
      break;
  }
  REXXAM_FAIL(kernel::X_E_FAIL,
              "Unimplemented XGI message app={:08X}, msg={:08X}, arg1={:08X}, "
              "arg2={:08X}",
              GetAppID(), message, buffer_ptr, buffer_length);
}

}  // namespace apps

}  // namespace xam
}  // namespace rex
