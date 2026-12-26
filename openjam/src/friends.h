// NBA JAM: On Fire Edition - in-game friends list for SERVER OPENJAM. See friends.cpp.
#pragma once

#include <memory>

namespace rex {
namespace ui {
class IDialog;
}  // namespace ui
}  // namespace rex

// The window, as an overlay. Starts the network thread if openjam_online.ini has an account.
std::unique_ptr<rex::ui::IDialog> NbaFriendsMake();

// Called by the game thread with player 1's XINPUT_STATE: in the main menu it removes X (opens the window).
void NbaFriendsPadFilter(unsigned char* pad);
