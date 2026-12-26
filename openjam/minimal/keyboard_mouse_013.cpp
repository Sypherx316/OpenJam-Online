// NBA JAM: On Fire Edition - keyboard and mouse
//
// The keyboard goes through the engine's own keyboard pad (hid.mnk_mode),
// which is merged with a real controller on player one, so both work at once
// and nothing has to be switched.
//
// The mouse is handled here, because its buttons mean different things on the
// court and in a menu:
//
//              court               menus
//   left       shoot / block (X)   accept (A); on the main menu, the row
//                                  under the mouse (menu_pointer_013.cpp)
//   right      pass / switch (A)   go back (B)
//   middle     turbo               -
//   wheel      -                   up / down
//
// "Court" is whatever the ultrawide code sees as a 3D match camera, so the
// pause menu counts as court.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

#include <rex/hid/input_system.h>
#include <rex/input_keys.h>
#include <rex/logging.h>
#include <rex/settings_registry.h>

bool NbaMatchOnScreen();  // minimal/ultrawide.cpp
bool NbaMenuPointer(bool left_down, bool allowed, uint16_t& bits);  // minimal/menu_pointer_013.cpp
void NbaQuickMatchPad(uint16_t& bits);                              // minimal/menu_pointer_013.cpp

namespace {

std::atomic<rex::hid::IInputSystem*> g_input{nullptr};
std::atomic<bool> g_ui_has_mouse{false};

}  // namespace

// The default keys, at the title layer: a config file or the command line wins.
void NbaKeyboardDefaults(rex::SettingsRegistry& settings) {
  static constexpr struct {
    const char* name;
    const char* value;
  } kDefaults[] = {
      {"hid.mnk_mode", "true"},
      // the pointer hides after this many idle seconds and comes back on a
      // move or a click
      {"ui.cursor_timeout", "2.5"},
      // movement
      {"hid.keybind_lstick_up", "W,Up"},
      {"hid.keybind_lstick_down", "S,Down"},
      {"hid.keybind_lstick_left", "A,Left"},
      {"hid.keybind_lstick_right", "D,Right"},
      {"hid.keybind_rstick_up", ""},
      {"hid.keybind_rstick_down", ""},
      {"hid.keybind_rstick_left", ""},
      {"hid.keybind_rstick_right", ""},
      // turbo is Space and not Shift: the engine ignores plain W/A/S/D while
      // Shift, Ctrl or Alt is held
      {"hid.keybind_right_trigger", "Space"},
      {"hid.keybind_left_trigger", "U"},  // second turbo, for the Dazzle moves
      {"hid.keybind_x", "K"},             // shoot / block
      {"hid.keybind_a", "J"},             // pass / switch player, accept
      {"hid.keybind_b", "L,Backspace"},   // spin / steal, go back
      {"hid.keybind_y", "I"},
      {"hid.keybind_left_shoulder", "Q"},
      {"hid.keybind_right_shoulder", "E"},
      {"hid.keybind_start", "Return,Escape"},
      {"hid.keybind_back", "Tab"},
  };
  for (const auto& d : kDefaults) {
    if (auto done = settings.SetText(rex::SettingLayer::kTitle, d.name, d.value); !done) {
      REXLOG_WARN("keyboard: {}: {}", d.name, done.error().message);
    }
  }
}

void NbaMouseAttach(rex::hid::IInputSystem* input) { g_input = input; }

rex::hid::IInputSystem* NbaInput() { return g_input.load(); }

// Told every UI frame whether one of the port's own windows is under the mouse.
void NbaMouseUiBusy(bool busy) { g_ui_has_mouse = busy; }

// The pad buttons the mouse is holding right now. `trigger` is set to 255 while
// turbo is held. Called once per pad read of player one.
uint16_t NbaMouseButtons(uint8_t& trigger) {
  trigger = 0;
  rex::hid::IInputSystem* input = g_input.load();
  if (!input) return 0;

  const bool court = NbaMatchOnScreen();
  const bool blocked = g_ui_has_mouse.load();
  uint16_t bits = 0;
  static constexpr uint16_t kIgnored = 0xFFFF;

  // A button keeps the meaning it had when it went down, so a click that
  // starts a match does not turn into a shot while still held.
  const auto button = [&](rex::MouseButton which, uint16_t& latched, uint16_t on_court,
                          uint16_t in_menu) {
    if (!input->IsButtonDown(which)) {
      latched = 0;
    } else if (!latched) {
      // A click on the port's own screens stays ignored until released.
      latched = blocked ? kIgnored : (court ? on_court : in_menu);
    }
    if (latched != kIgnored) bits |= latched;
  };
  static uint16_t left = 0, right = 0;
  NbaQuickMatchPad(bits);
  // On the main menu a click picks the row under the mouse, not the
  // highlighted one.
  const bool pointed = NbaMenuPointer(input->IsButtonDown(rex::MouseButton::kLeft),
                                      !court && !blocked, bits);
  button(rex::MouseButton::kLeft, left, 0x4000, pointed ? kIgnored : 0x1000);  // X / A
  button(rex::MouseButton::kRight, right, 0x1000, 0x2000);  // A / B
  if (court && !blocked && input->IsButtonDown(rex::MouseButton::kMiddle)) trigger = 0xFF;

  // Each wheel notch is one press of up or down: held 70 ms, released 70 ms.
  using Clock = std::chrono::steady_clock;
  static int pending = 0;
  static uint16_t pressing = 0;
  static Clock::time_point since{};
  const int turned = input->TakeWheel();
  if (!court && !blocked) {
    pending += turned;
    if (pending > 6) pending = 6;
    if (pending < -6) pending = -6;
  } else {
    pending = 0;
  }
  const auto now = Clock::now();
  const auto held = now - since;
  if (held >= std::chrono::milliseconds(140) && pending != 0) {
    pressing = pending > 0 ? 0x0001 : 0x0002;
    pending += pending > 0 ? -1 : 1;
    since = now;
    bits |= pressing;
  } else if (held < std::chrono::milliseconds(70)) {
    bits |= pressing;
  }
  return bits;
}
