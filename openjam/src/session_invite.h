// Arena invitations: the host sends its game session, the guest hands it to the game.
#pragma once

#include <string>

// True while the last session the game created for presence was a room (lobby), not a match.
bool NbaSessionInLobby();

// Hex of the 60-byte XSESSION_INFO of the session this game is hosting; empty if none.
std::string NbaSessionInviteHost();

// "hostinfo:inviterxuid:myxuid" (hex), from the server. The game receives it as an accepted invite.
void NbaSessionInviteSet(const std::string& blob);
