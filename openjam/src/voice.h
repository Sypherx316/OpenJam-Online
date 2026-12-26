// NBA JAM: On Fire Edition - room and match voice. See voice.cpp.
#pragma once

#include <string>
#include <vector>

struct ImGuiIO;

// Once per frame, from the friends list drawing. server = the one in openjam_online.ini.
// user = your account; room = your room number (0 = no room).
void NbaVoiceDraw(ImGuiIO& io, const std::string& server, const std::string& user, int room);
void NbaVoiceShutdown();
// For the panel: -1 = voice disabled, 0 = mic open, 1 = listen only, 2 = off.
int NbaVoiceState();
bool NbaVoiceTalking(const std::string& name);  // their voice is playing (or yours is being sent)
// Muted names in lowercase ("" = unnamed rival). Called every frame; does not touch the others.
void NbaVoiceMuted(const std::vector<std::string>& names);
