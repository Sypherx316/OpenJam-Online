/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include "xam/xam_state.h"
#include <rex/kernel/object/module_object.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/title_runtime.h>
#include <rex/platform/thread.h>
#include <rex/ppc/call.h>
#include "xam/xam_ui.h"
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/kernel/thread_registry.h>
#include <rex/types.h>
#include <rex/kernel/title_runtime.h>
#include "xam/enumerator_object.h"
#include <rex/kernel/types/status.h>
#include "xam/categories.h"
#include "xam/online/live_api.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

#if REX_PLATFORM_WIN32
#include <rex/platform.h>
#endif

#include <format>
#include "xam/xam_bodies.h"

namespace rex {
namespace xam {

using namespace rex::kernel;

u32 EnumerateItems(u32 handle, u32 flags, MappedVoid buffer_ptr, u32* items_returned,
                   u32 overlapped_ptr) {
  REX_ASSERT(flags == 0);

  if (!CurrentTitle().objects.Get<EnumeratorObject>(handle)) {
    return kernel::X_ERROR_INVALID_HANDLE;
  }

  auto run = [handle, buffer_ptr](u32& extended_error, u32& length,
                                  bool& results_in_buffer) -> kernel::X_RESULT {
    kernel::X_RESULT result;
    u32 item_count = 0;
    auto e = CurrentTitle().objects.Get<EnumeratorObject>(handle);
    if (!e) {
      result = kernel::X_ERROR_INVALID_HANDLE;
    } else if (!buffer_ptr) {
      result = kernel::X_ERROR_INVALID_PARAMETER;
    } else {
      result = e->write_items(buffer_ptr.GetGuestAddress(), buffer_ptr.As<u8*>(), &item_count);
      results_in_buffer = e->results_in_buffer;
    }
    extended_error = kernel::XHRESULTFromWin32(result);
    length = item_count;
    return result;
  };

  if (items_returned) {
    REX_ASSERT(!overlapped_ptr);
    u32 extended_error;
    u32 item_count;
    bool results_in_buffer = false;
    kernel::X_RESULT result = run(extended_error, item_count, results_in_buffer);
    *items_returned = result == kernel::X_ERROR_SUCCESS ? item_count : 0;
    return result;
  } else if (overlapped_ptr) {
    REX_ASSERT(!items_returned);
    CurrentTitle().overlapped_dispatcher.CompleteDeferred(
        overlapped_ptr, [run = std::move(run)]() mutable {
          u32 extended_error = 0;
          u32 length = 0;
          bool results_in_buffer = false;
          const kernel::X_RESULT result = run(extended_error, length, results_in_buffer);
          return kernel::CompletionOptions{.result = result == kernel::X_ERROR_SUCCESS
                                                         ? result
                                                         : kernel::X_ERROR_FUNCTION_FAILED,
                                           .extended_error = extended_error,
                                           .length = results_in_buffer ? 0 : length};
        });
    return kernel::X_ERROR_IO_PENDING;
  } else {
    REX_ASSERT_ALWAYS();
    return kernel::X_ERROR_INVALID_PARAMETER;
  }
}

u32 XamEnumerate_entry(u32 handle, u32 flags, MappedVoid buffer, [[maybe_unused]] u32 buffer_length,
                       MappedU32 items_returned, GuestPtrT<kernel::XOVERLAPPED> overlapped) {
  u32 item_count = 0;
  auto result =
      EnumerateItems(handle, flags, buffer, !overlapped.GetGuestAddress() ? &item_count : nullptr,
                     overlapped.GetGuestAddress());
  if (!overlapped && items_returned) {
    *items_returned = item_count;
  }
  return result;
}

// XTitleServerCreateEnumerator (compiled inside the game) asks for this message. Each entry is
// a 208-byte XTITLE_SERVER_INFO: IN_ADDR, DWORD dwFlags, CHAR szServerInfo[200].
constexpr u32 kTitleServerOpenMessage = 0x00058039;
constexpr u32 kTitleServerInfoSize = 208;
constexpr u32 kTitleServerMaxItems = 1000;

u32 XamCreateEnumeratorHandle_entry(u32 user_index, u32 app_id, u32 open_message,
                                    u32 close_message, u32 extra_size, u32 item_count, u32 flags,
                                    MappedU32 out_handle) {
  if (open_message != kTitleServerOpenMessage || !online::LiveApi::Enabled() || !out_handle ||
      !item_count || item_count > kTitleServerMaxItems) {
    return kernel::X_ERROR_INVALID_PARAMETER;
  }

  auto items = std::make_shared<StaticItemList>(item_count, kTitleServerInfoSize);
  std::vector<online::TitleServer> servers;
  online::LiveApi::GetServers(servers);
  for (const auto& server : servers) {
    if (items->GetItemCount() >= item_count) {
      break;
    }
    u8* item = items->Append();
    std::memcpy(item, &server.address_net, sizeof(server.address_net));
    const be_u32 server_flags = server.flags;
    std::memcpy(item + 4, &server_flags, sizeof(server_flags));
    const size_t length = std::min<size_t>(server.description.size(), 199);
    std::memcpy(item + 8, server.description.data(), length);
  }
  REXXAM_INFO("Online: title server list: {}", items->GetItemCount());

  EnumeratorObject enumerator(item_count, kTitleServerInfoSize,
                              [items](u32, u8* buffer_data, u32* written_count) -> u32 {
                                const u32 result = items->Write(buffer_data, written_count);
                                return result;
                              });
  kernel::X_HANDLE handle = 0;
  void* extra = nullptr;
  const auto status = CreateEnumerator(
      &handle, EnumeratorInit{user_index, app_id, open_message, close_message, flags},
      std::move(enumerator), extra_size, &extra);
  if (status != kernel::X_STATUS_SUCCESS) {
    return kernel::X_ERROR_FUNCTION_FAILED;
  }
  if (extra && extra_size) {
    std::memset(extra, 0, extra_size);
  }
  *out_handle = handle;
  return kernel::X_ERROR_SUCCESS;
}

u32 XamGetPrivateEnumStructureFromHandle_entry(u32 handle, MappedU32 out_object_ptr) {
  auto e = CurrentTitle().objects.Get<EnumeratorObject>(handle);
  if (!e) {
    return kernel::X_STATUS_INVALID_HANDLE;
  }

  if (auto retained = CurrentTitle().objects.Reference(e.GetSlot()); !retained) {
    return kernel::ToXStatus(retained);
  }

  if (out_object_ptr.GetGuestAddress()) {
    *out_object_ptr = e.GetGuestAddress();
  }

  return kernel::X_STATUS_SUCCESS;
}

}  // namespace xam
}  // namespace rex

REX_XAM_BODY(__imp__XamEnumerate, rex::xam::XamEnumerate_entry)
REX_XAM_BODY(__imp__XamCreateEnumeratorHandle, rex::xam::XamCreateEnumeratorHandle_entry)
REX_XAM_BODY(__imp__XamGetPrivateEnumStructureFromHandle,
             rex::xam::XamGetPrivateEnumStructureFromHandle_entry)
