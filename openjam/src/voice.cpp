// NBA JAM: On Fire Edition - room voice (up to 8, in and out of a match) and match voice.
//
// Here we only decide when there is voice, handle the mute key and draw the indicator; sound and
// network are in voice_core.cpp, on their own thread. F10 (or Back + R3 on the controller) cycles:
// mic open -> listen only -> voice off. Joining a room opens the mic again. In
// openjam_voz.ini: voz=0 removes it; micro=0 only listens and never opens the microphone (machines with no mic: on
// Linux the "input" may be the sound output).

#include "voice.h"

#include "apt_trace.h"
#include "host.h"
#include "host_pad.h"
#include "lang.h"
#include "mod_picker.h"
#include "voice_core.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>

#include <rex/cvar.h>
#include <rex/logging.h>

bool NbaMatchOnScreen();  // minimal/ultrawide.cpp
int NbaFrontEndArena();   // src/apt_trace.cpp

namespace {

constexpr double kGrace = 20.0;  // breaks and replays: the court camera goes away for a while
constexpr uint16_t kBack = 0x0020, kR3 = 0x0080;

struct Voice {
  bool loaded = false, enabled = true, mic = true;
  NbaVoiceOptions options;
  NbaVoiceMode mode = NbaVoiceMode::kOn;
  double court_at = -1000.0, flash_until = 0.0;
  bool combo = false;
  int room = 0;
  std::vector<std::string> muted;
  NbaVoiceStatus last;
  std::unique_ptr<NbaHostPads> pads;
};

Voice& V() {
  static Voice voice;
  return voice;
}

std::string Trim(const std::string& s) {
  const char* ws = " \t\r\n\"'";
  const auto b = s.find_first_not_of(ws);
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

void Load(Voice& v, const std::string& server) {
  v.loaded = true;
  v.options.server = server;
  std::ifstream ini("openjam_voz.ini");
  if (!ini) ini.open(NbaExeDir() / "openjam_voz.ini");
  for (std::string line; std::getline(ini, line);) {
    const auto eq = line.find('=');
    if (eq == std::string::npos || line[0] == '#' || line[0] == ';') continue;
    const std::string key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
    if (key == "voz") v.enabled = value != "0";
    else if (key == "micro") v.mic = value != "0";
    else if (key == "puerto" && std::atoi(value.c_str()) > 0) v.options.port = std::atoi(value.c_str());
    else if (key == "umbral") v.options.gate = std::clamp(std::atoi(value.c_str()), 0, 32767);
  }
  if (!v.mic) v.mode = NbaVoiceMode::kMuted;
  REXLOG_INFO("voice: {} (port {}, threshold {}, mic {})", v.enabled ? "on" : "off", v.options.port,
              v.options.gate, v.mic ? "si" : "no");
}

void Log(const NbaVoiceStatus& now, const NbaVoiceStatus& before) {
  if (now.peer != before.peer) {
    REXLOG_INFO("voice: {} (sent {}, received {})", now.peer ? "someone to talk to" : "nobody",
                now.sent, now.received);
  }
  if (now.mic_open && !before.mic_open) REXLOG_INFO("voice: microphone opened: {}", now.mic_name);
  if (now.mic_failed && !before.mic_failed) REXLOG_INFO("voice: could not open the microphone");
}

struct Line {
  std::string label;
  ImU32 color;
};

// Speaker icon: the body, the cone and two waves.
void Speaker(ImDrawList* dl, float x, float y, float s, ImU32 color) {
  const ImVec2 cone[4] = {{x + 4 * s, y + 5 * s}, {x + 9 * s, y + 1 * s}, {x + 9 * s, y + 15 * s}, {x + 4 * s, y + 11 * s}};
  dl->AddRectFilled(ImVec2(x, y + 5 * s), ImVec2(x + 4 * s, y + 11 * s), color);
  dl->AddConvexPolyFilled(cone, 4, color);
  for (const float radius : {4.0f, 8.0f}) {
    dl->PathArcTo(ImVec2(x + 10 * s, y + 8 * s), radius * s, -0.9f, 0.9f);
    dl->PathStroke(color, 0, 1.6f * s);
  }
}

// No box and no title: one line per person talking (two at most), and nothing when all are quiet.
// `mine` keeps your line for a few seconds when you change the mic with F10.
void Paint(const ImGuiIO& io, const Voice& v, const NbaVoiceStatus& status, bool mine) {
  const ImU32 kTalk = IM_COL32(255, 255, 255, 255), kDim = kTalk;  // todo blanco
  std::vector<Line> lines;
  std::string me = v.options.user.empty() ? std::string(Tr("You", "Tu")) : v.options.user;
  if (v.mode == NbaVoiceMode::kOff) me += Tr(" (voice off)", " (voz apagada)");
  else if (v.mode == NbaVoiceMode::kMuted) me += v.mic ? Tr(" (mic off)", " (mic apagado)") : Tr(" (listen only)", " (solo escuchas)");
  else if (status.mic_failed) me += Tr(" (no mic)", " (sin mic)");
  const bool talking = status.talking && v.mode == NbaVoiceMode::kOn;
  if (talking || mine) lines.push_back({me, talking ? kTalk : kDim});
  for (const auto& t : status.others) {
    if (t.talking && lines.size() < 2) lines.push_back({t.name.empty() ? std::string(Tr("Player", "Jugador")) : t.name, kTalk});
  }

  // Bottom right and one and a half times larger than the window's font.
  const float s = 1.5f * (std::max)(0.5f, (std::min)(io.DisplaySize.x / 1280.0f, io.DisplaySize.y / 720.0f));
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  ImFont* font = NbaTextFont();
  for (size_t i = 0; i < lines.size(); ++i) {
    const char* text = lines[i].label.c_str();
    const float width = 25.0f * s + font->CalcTextSizeA(16.0f * s, FLT_MAX, 0.0f, text).x;
    const float x = io.DisplaySize.x - 24.0f * s - width;
    const float top = io.DisplaySize.y - 40.0f * s - 22.0f * s * float(lines.size() - 1 - i);
    Speaker(dl, x + 1.0f * s, top + 1.0f * s, s, IM_COL32(0, 0, 0, 200));  // shadow: readable without a background
    Speaker(dl, x, top, s, lines[i].color);
    dl->AddText(font, 16.0f * s, ImVec2(x + 26.0f * s, top + 1.0f * s), IM_COL32(0, 0, 0, 220), text);
    dl->AddText(font, 16.0f * s, ImVec2(x + 25.0f * s, top), lines[i].color, text);
  }
}

}  // namespace

void NbaVoiceDraw(ImGuiIO& io, const std::string& server, const std::string& user, int room) {
  Voice& v = V();
  if (!v.loaded) {
    v.options.user = user;
    Load(v, server);
  }
  if (!v.enabled) return;
  NbaVoiceCoreStart(v.options);  // only the first time starts the thread

  const double now = ImGui::GetTime();
  if (NbaMatchOnScreen()) v.court_at = now;
  if (NbaFrontEndOnMainMenu() || NbaFrontEndArena()) v.court_at = -1000.0;  // out of the match: cut right away
  if (room != v.room) {  // joining a room opens the mic by itself
    if (room != 0) v.mode = v.mic ? NbaVoiceMode::kOn : NbaVoiceMode::kMuted;
    v.room = room;
  }
  const bool active = room != 0 || now - v.court_at < kGrace;

  if (active) {
    if (!v.pads) {
      v.pads = std::make_unique<NbaHostPads>(NbaPathFromUtf8(rex::cvar::Query<std::string>("hid_mappings_file")));
    }
    NbaHostPadState pad;
    const bool combo = v.pads->Poll(pad, false) && (pad.buttons & (kBack | kR3)) == (kBack | kR3);
    const bool pressed = (combo && !v.combo) || ImGui::IsKeyPressed(ImGuiKey_F10, false);
    v.combo = combo;
    if (pressed) {
      v.mode = v.mode == NbaVoiceMode::kOn      ? NbaVoiceMode::kMuted
               : v.mode == NbaVoiceMode::kMuted ? NbaVoiceMode::kOff
                                                : (v.mic ? NbaVoiceMode::kOn : NbaVoiceMode::kMuted);
      v.flash_until = now + 3.0;  // show the change even if nobody is there
      REXLOG_INFO("voice: mode {}", v.mode == NbaVoiceMode::kOn      ? "mic open"
                                  : v.mode == NbaVoiceMode::kMuted ? "listen only"
                                                                   : "apagada");
    }
  }

  NbaVoiceCoreSet(active, v.mode);
  NbaVoiceCoreMute(v.muted);
  const NbaVoiceStatus status = NbaVoiceCoreStatus();
  Log(status, v.last);
  v.last = status;
  if (active) Paint(io, v, status, now < v.flash_until);
}

void NbaVoiceMuted(const std::vector<std::string>& names) { V().muted = names; }

int NbaVoiceState() {
  const Voice& v = V();
  if (!v.loaded || !v.enabled) return -1;
  return v.mode == NbaVoiceMode::kOn ? 0 : v.mode == NbaVoiceMode::kMuted ? 1 : 2;
}

bool NbaVoiceTalking(const std::string& name) {
  const Voice& v = V();
  const auto same = [&name](const std::string& other) {
    return std::equal(name.begin(), name.end(), other.begin(), other.end(), [](unsigned char a, unsigned char b) {
      return std::tolower(a) == std::tolower(b);
    });
  };
  if (same(v.options.user)) return v.last.talking && v.mode == NbaVoiceMode::kOn;
  for (const auto& t : v.last.others) {
    if (same(t.name)) return t.talking && !t.muted;
  }
  return false;
}

void NbaVoiceShutdown() {
  NbaVoiceCoreStop();
  V().pads.reset();
}
