#pragma once
// The v0.10 cvar calls the port's video settings use, over the v0.13 settings
// registry. Names are the ones saved in nbajam_video.toml.

#include <cstdint>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

#include <rex/logging.h>
#include <rex/settings_registry.h>
#include <rex/setting.h>

namespace rex::cvar {

// The port's own settings, which the engine does not have.
inline std::mutex g_own_lock;
inline std::map<std::string, std::string, std::less<>> g_own{{"ultrawide", "true"},
                                                               {"hid_mappings_file", ""}};

inline std::string_view EngineName(std::string_view name) {
  if (name == "fullscreen") return "ui.fullscreen";
  if (name == "window_width") return "ui.window_width";
  if (name == "window_height") return "ui.window_height";
  if (name == "vsync") return "gpu.vsync";
  if (name == "game_data_root") return "title.game_root";
  if (name == "update_root") return "title.update_root";
  if (name == "user_root") return "app.user_root";
  if (name == "resolution_scale" || name == "draw_resolution_scale_x") return "gpu.resolution_scale_x";
  if (name == "draw_resolution_scale_y") return "gpu.resolution_scale_y";
  if (name == "present_letterbox") return "gpu.xenos.present_letterbox";
  return {};
}

inline std::string Text(std::string_view name) {
  {
    std::lock_guard lock(g_own_lock);
    if (auto it = g_own.find(name); it != g_own.end()) return it->second;
  }
  const auto engine = EngineName(name);
  if (!engine.empty()) {
    if (auto found = REX_SETTINGS().Find(engine)) return (*found)->GetText();
  }
  return {};
}

inline void SetFlagByName(std::string_view name, std::string_view value) {
  {
    std::lock_guard lock(g_own_lock);
    if (auto it = g_own.find(name); it != g_own.end()) {
      it->second = value;
      return;
    }
  }
  const auto engine = EngineName(name);
  if (engine.empty()) return;
  if (auto done = REX_SETTINGS().SetText(engine, value); !done) {
    REXLOG_WARN("video: could not set {}: {}", engine, done.error().message);
  }
}

template <typename T>
T Query(std::string_view name) {
  const std::string text = Text(name);
  if constexpr (std::is_same_v<T, std::string>) {
    return text;
  } else if constexpr (std::is_same_v<T, bool>) {
    return text == "true" || text == "1";
  } else {
    return static_cast<T>(std::atoll(text.c_str()));
  }
}

}  // namespace rex::cvar
