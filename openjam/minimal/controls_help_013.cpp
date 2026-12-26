// NBA JAM: On Fire Edition - keyboard version of the Controls screen
//
// On the game's own Options > Controls screen the picture of the controller is
// covered with a keyboard and mouse version of the same tab, and F1 (or a click
// on its prompt beside "Back") switches between the two. The screen is noticed
// by a block of its script (src/apt_trace.cpp). The tab is followed by counting
// the trigger presses that change it, and Back leaves.

#include <algorithm>
#include <atomic>
#include <string>
#include <cstdint>
#include <cstring>
#include <memory>

#ifdef _WIN32
#include <windows.h>
#endif

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_surface.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <rex/logging.h>
#include <rex/hid/input_system.h>
#include <rex/hid/pad.h>
#include <rex/input_keys.h>
#include <rex/ui/ui_system.h>

bool NbaWideShown();                    // minimal/ultrawide.cpp
void NbaPointerAt(float u, float v);    // minimal/menu_pointer_013.cpp
void NbaMouseUiBusy(bool busy);         // minimal/keyboard_mouse_013.cpp
rex::hid::IInputSystem* NbaInput();     // minimal/keyboard_mouse_013.cpp

namespace {

std::atomic<bool> g_on_screen{false};  // the game's Controls screen is up
std::atomic<int> g_tab{0};             // 0 on-ball, 1 defense, 2 off-ball

// The keyboard version of each tab is a picture inside the executable
// (res/app.rc, ids 101 to 103 in tab order), drawn by
// tools/make_controls_art.ps1.
ImTextureData* TabPicture(int tab) {
  static ImTextureData* pictures[3]{};
  static bool tried[3]{};
  if (tried[tab]) return pictures[tab];
  tried[tab] = true;
#ifdef _WIN32
  HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(101 + tab), MAKEINTRESOURCEW(10));  // 10: RCDATA
  HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
  if (!loaded) return nullptr;
  SDL_Surface* png = SDL_LoadPNG_IO(
      SDL_IOFromConstMem(LockResource(loaded), SizeofResource(nullptr, found)), true);
#else
  // Linux: no embedded resources (res/app.rc is Windows-only); the images go as files
  // next to the game, in controls/onball.png, defense.png and offball.png (copies of res/controls).
  static const char* const kNames[3] = {"onball", "defense", "offball"};
  SDL_Surface* png = SDL_LoadPNG((std::string("controls/") + kNames[tab] + ".png").c_str());
#endif
  SDL_Surface* rgba = png ? SDL_ConvertSurface(png, SDL_PIXELFORMAT_RGBA32) : nullptr;
  SDL_DestroySurface(png);
  if (!rgba) {
    REXLOG_WARN("controls: picture {} could not be read: {}", tab, SDL_GetError());
    return nullptr;
  }
  auto* texture = IM_NEW(ImTextureData)();
  texture->Create(ImTextureFormat_RGBA32, rgba->w, rgba->h);
  for (int y = 0; y < rgba->h; ++y) {
    std::memcpy(texture->GetPixelsAt(0, y),
                static_cast<const uint8_t*>(rgba->pixels) + y * rgba->pitch, size_t(rgba->w) * 4);
  }
  texture->UseColors = true;
  ImGui::RegisterUserTexture(texture);
  SDL_DestroySurface(rgba);
  return pictures[tab] = texture;
}

// Covers the controller with the tab's picture, and the controller buttons in
// the header and beside "Back" with their keys. Positions are in a 1019 x 573
// picture of the screen and scaled to wherever it is shown.
void ScreenPicture(ImDrawList* list, float w, float h, int tab) {
  ImTextureData* picture = TabPicture(tab);
  if (!picture) return;
  const float shown = (std::min)(h, w / (NbaWideShown() ? 21.0f / 9.0f : 16.0f / 9.0f));
  const float s = shown / 573.0f;
  const float x0 = w * 0.5f - 509.5f * s, y0 = (h - shown) * 0.5f;
  const auto at = [&](float x, float y) { return ImVec2{x0 + x * s, y0 + y * s}; };
  list->AddImage(picture->GetTexRef(), at(172, 130), at(847, 485));

  const auto cap = [&](float x, float y, float width, const char* name) {
    const ImVec2 a = at(x - width * 0.5f, y - 9), b = at(x + width * 0.5f, y + 9);
    list->AddRectFilled(a, b, IM_COL32(215, 220, 230, 255), 4 * s);
    const ImVec2 text = ImGui::GetFont()->CalcTextSizeA(12 * s, 10000.0f, 0.0f, name);
    list->AddText(ImGui::GetFont(), 12 * s,
                  {(a.x + b.x - text.x) * 0.5f, (a.y + b.y - text.y) * 0.5f},
                  IM_COL32(20, 22, 30, 255), name);
  };
  cap(210, 115.5f, 24, "U");
  cap(808.5f, 115.5f, 40, "SPACE");
  cap(801.5f, 508, 18, "L");
}

// The game's own style of prompt, beside "Back": [F1] and what pressing it
// shows. Returns whether the mouse is on it.
bool Prompt(ImDrawList* list, const ImGuiIO& io, float w, float h, bool keys_shown) {
  const float shown = (std::min)(h, w / (NbaWideShown() ? 21.0f / 9.0f : 16.0f / 9.0f));
  const float s = shown / 573.0f;
  const float x0 = w * 0.5f - 509.5f * s, y0 = (h - shown) * 0.5f;
  const auto at = [&](float x, float y) { return ImVec2{x0 + x * s, y0 + y * s}; };
  const char* text = keys_shown ? "Controller" : "Keyboard + Mouse";
  ImFont* font = ImGui::GetFont();
  const float size = 16 * s;
  const float width = font->CalcTextSizeA(size, 10000.0f, 0.0f, text).x;
  // it ends a little before the game's "Back" button
  const float right = at(768, 0).x, left = right - width - 34 * s;
  const ImVec2 a{left, at(0, 499).y}, b{left + 26 * s, at(0, 517).y};
  const bool over = io.MousePos.x >= a.x && io.MousePos.x <= right && io.MousePos.y >= a.y &&
                    io.MousePos.y <= b.y;
  list->AddRectFilled(a, b, IM_COL32(215, 220, 230, 255), 4 * s);
  const ImVec2 f1 = font->CalcTextSizeA(12 * s, 10000.0f, 0.0f, "F1");
  list->AddText(font, 12 * s, {(a.x + b.x - f1.x) * 0.5f, (a.y + b.y - f1.y) * 0.5f},
                IM_COL32(20, 22, 30, 255), "F1");
  list->AddText(font, size, {b.x + 8 * s, (a.y + b.y - size) * 0.5f},
                over ? IM_COL32(110, 190, 255, 255) : IM_COL32_WHITE, text);
  return over;
}

class ControlsHelp : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO& io) override {
    const float w = io.DisplaySize.x, h = io.DisplaySize.y;
    const float shown = (std::min)(h, w / (NbaWideShown() ? 21.0f / 9.0f : 16.0f / 9.0f));
    if (shown > 0) {
      NbaPointerAt((io.MousePos.x - w * 0.5f) / shown, (io.MousePos.y - (h - shown) * 0.5f) / shown);
    }

    bool over_prompt = false;
    if (g_on_screen.load()) {
      ImDrawList* list = ImGui::GetForegroundDrawList();
      if (show_keys_) ScreenPicture(list, w, h, g_tab.load());
      over_prompt = Prompt(list, io, w, h, show_keys_);
      if (ImGui::IsKeyPressed(ImGuiKey_F1, false) ||
          (over_prompt && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
        show_keys_ = !show_keys_;
      }
    }
    NbaMouseUiBusy(io.WantCaptureMouse || over_prompt);
    return true;  // stays registered
  }

 private:
  bool show_keys_ = true;
};

}  // namespace

// The game has started its Controls screen, always on the first tab.
void NbaControlsScreenEntered() {
  g_tab = 0;
  g_on_screen = true;
}

// On the game's Controls screen the triggers change tab and Back (or the right
// mouse button, or Start) leaves. Called from the game's own pad read: asking
// the input system from the UI thread can lock the two against each other.
void NbaControlsFollow() {
  static bool was_lt = false, was_rt = false, was_back = false;
  rex::hid::IInputSystem* input = NbaInput();
  if (!input || !g_on_screen.load()) {
    was_lt = was_rt = was_back = false;
    return;
  }
  bool lt = false, rt = false, back = input->IsButtonDown(rex::MouseButton::kRight);
  if (auto pad = input->GetState(0)) {
    lt = pad->state.left_trigger >= 64;
    rt = pad->state.right_trigger >= 64;
    back = back || (pad->state.buttons & (rex::hid::kPadB | rex::hid::kPadStart)) != 0;
  }
  if (rt && !was_rt) g_tab = (g_tab.load() + 1) % 3;
  if (lt && !was_lt) g_tab = (g_tab.load() + 2) % 3;
  if (back && !was_back) g_on_screen = false;
  was_lt = lt;
  was_rt = rt;
  was_back = back;
}

std::unique_ptr<rex::ui::IDialog> NbaControlsHelpMake() {
  return std::make_unique<ControlsHelp>();
}
