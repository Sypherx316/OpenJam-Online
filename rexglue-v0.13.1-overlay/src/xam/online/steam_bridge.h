// Network bridge through Steam (Steam Networking Messages). Optional and off by default.
// Enabled with `steam=host` or `steam=join` in openjam_online.ini (or `steam_peer=<SteamID64>`
// to skip the lobby). Without those lines nothing of Steam is loaded: the usual behavior.
//
// The game sends all its match UDP to the "relay" IP handed out by the Blaze server
// (with `--steam` in blaze.py that IP is 127.77.0.1). SendTo detects that virtual IP and sends the
// datagram through Steam to the rival; what arrives from Steam is injected into the game's local port
// from 127.77.0.1:port, so the game sees the same source as with the relay.
#pragma once
#include <cstdint>
#include <string>

namespace rex::xam::online::steam {

constexpr uint32_t kVirtualIp = (127u << 24) | (77u << 16) | 1u;  // 127.77.0.1, host order

// true if the configuration asks for Steam (reads the ini once, starts the thread).
bool Enabled();
// Automatic mode: no ini and no server, with Steam open. Starts the game's local Blaze.
bool AutoLocal();
uint32_t VirtualIpNet();     // this player's unique private IP (network order), 0 if not automatic
std::string PersonaName();   // Steam name
// Real server IP (ini `server=`, host order); the game sends its match UDP to it:3659.
uint32_t ServerIp();
// Source the game sees: the virtual IP is presented as the server's (the relay it expects).
uint32_t MapFrom(uint32_t ip);
// If `ip` (host order) is the virtual IP: sends through Steam and returns true (do not use the socket).
bool TrySend(uint32_t ip, uint16_t port, const uint8_t* data, uint32_t len);

}  // namespace rex::xam::online::steam
