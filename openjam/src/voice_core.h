// Voice between players: microphone -> SERVER OPENJAM voice relay (separate UDP) -> speaker.
// Does not depend on the game or touch its traffic.
#pragma once

#include <string>
#include <vector>

enum class NbaVoiceMode { kOn, kMuted, kOff };  // mic open / listen only / nothing

// Another player you are talking with (room or match). empty name = old client.
struct NbaVoiceTalker {
  std::string name;
  bool talking = false;  // their voice is arriving now
  bool muted = false;    // you muted them
};

struct NbaVoiceStatus {
  bool peer = false;           // there is someone to talk to
  bool mic_open = false;       // the microphone is capturing
  bool mic_failed = false;     // no microphone or it could not be opened
  bool talking = false;        // your voice is being sent
  bool remote_talking = false; // someone's voice is arriving
  std::vector<NbaVoiceTalker> others;
  unsigned sent = 0, received = 0;  // voice packets
  std::string mic_name;
};

struct NbaVoiceOptions {
  std::string server;
  int port = 3661;
  int gate = 150;  // minimum volume (0-32767) to send; 0 = always send
  std::string user;  // account name: with it, the server knows which room you are in
};

void NbaVoiceCoreStart(const NbaVoiceOptions& options);
// active = there is a room or match: the server is told and, if someone is there, audio is opened.
void NbaVoiceCoreSet(bool active, NbaVoiceMode mode);
NbaVoiceStatus NbaVoiceCoreStatus();
// Muted names in lowercase ("" = unnamed clients): their voice is discarded.
void NbaVoiceCoreMute(const std::vector<std::string>& names);
void NbaVoiceCoreStop();
