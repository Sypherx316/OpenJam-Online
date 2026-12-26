// Minimal flicker test: the port's mid-asm hooks as no-ops (false = run the
// game's own code).
#include "generated/default/nbajam_ofe_funcs.h"

#include <mutex>

#include "guest_base.h"
#include "null_page.h"

uint16_t NbaMouseButtons(uint8_t& trigger);  // minimal/keyboard_mouse_013.cpp
void NbaControlsFollow();                     // minimal/controls_help_013.cpp
void NbaFriendsPadFilter(unsigned char* pad);  // src/friends.cpp

void NbaMenuExitLaunch(PPCRegister&, PPCRegister&) {}
void NbaMenuExitRequested() {}
void NbaSaveLookupFullId(PPCRegister&, PPCRegister&, PPCRegister&, PPCRegister&, PPCRegister&) {}
// Runs once a frame on a guest thread: the safe place to open guest zero.
// It also sits right after the game reads a pad, which is where the mouse is
// added to player one (r26 = player). The game reads twice: first the pad
// itself into r1+96, then a second kind of device into r1+208 - whose status is
// the r3 here, "not connected" - and works from the first.
void NbaScriptedInput(PPCRegister& r1, PPCRegister& r26, PPCRegister&) {
  static std::once_flag once;
  std::call_once(once, NbaMapNullPage);
  if (r26.u32 != 0) return;
  // XINPUT_STATE: packet number, buttons (big endian), left and right trigger.
  uint8_t* pad = reinterpret_cast<uint8_t*>(NbaGuestBase() + (r1.u32 + rex::ppc::kRedZone) + 96);
  NbaFriendsPadFilter(pad);  // X alone opens the friends list on the main menu
  NbaControlsFollow();
  uint8_t trigger = 0;
  const uint16_t bits = NbaMouseButtons(trigger);
  if (!bits && !trigger) return;
  pad[4] |= uint8_t(bits >> 8);
  pad[5] |= uint8_t(bits);
  if (trigger) pad[7] = trigger;
}
