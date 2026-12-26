// nbajam_ofe on ReXGlue v0.13.1

#include <cstring>
#include <memory>
#include <string>

#include <imgui.h>
#include <rex/app/title_app.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/ui_system.h>

#include "generated/default/nbajam_ofe_init.h"
#include "host.h"
#include "mod_picker.h"
#include "friends.h"
#include "mod_saves.h"
#include "mod_swap.h"
#include "save_migration.h"

#if defined(_WIN32)
#include <shlobj.h>
#endif

void NbaUnpackIfAsked();   // minimal/unpack_013.cpp
void NbaVideoLoadSaved();  // minimal/video_settings_013.cpp
void NbaAskGamertagOnce(const std::filesystem::path& exe_dir);  // minimal/gamertag_013.cpp

unsigned long long NbaGuestFrameCount();     // minimal/ultrawide.cpp
float NbaCurtainCover(float window_aspect);  // minimal/ultrawide.cpp

void NbaKeyboardDefaults(rex::SettingsRegistry& settings);  // minimal/keyboard_mouse_013.cpp
void NbaMouseAttach(rex::hid::IInputSystem* input);
std::unique_ptr<rex::ui::IDialog> NbaControlsHelpMake();    // minimal/controls_help_013.cpp

namespace {

// The 16:9 to 21:9 curtain on court entry, drawn over the game picture.
class Curtain : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO& io) override {
    const float w = io.DisplaySize.x, h = io.DisplaySize.y;
    const float cover = h > 0 ? NbaCurtainCover(w / h) : 0.0f;
    if (cover > 0.0f) {
      const float side = cover * w * 0.5f;
      ImDrawList* list = ImGui::GetForegroundDrawList();
      list->AddRectFilled({0, 0}, {side + 1, h}, IM_COL32_BLACK);
      list->AddRectFilled({w - side - 1, 0}, {w, h}, IM_COL32_BLACK);
    }
    TitleRate(io.DeltaTime);
    return true;  // stays registered
  }

 private:
  // The window carries the game's name and its own frame rate (not the
  // display's), rewritten twice a second.
  void TitleRate(float delta) {
    since_ += delta;
    if (since_ < 0.5f) return;
    const auto frames = NbaGuestFrameCount();
    const int fps = int(double(frames - frames_) / since_ + 0.5);
    frames_ = frames;
    since_ = 0.0f;
    if (fps == fps_) return;
    fps_ = fps;
    (void)REX_SETTINGS().SetText("ui.title",
                                 "NBA JAM: On Fire Edition PC - " + std::to_string(fps) + " fps");
  }
  unsigned long long frames_ = 0;
  float since_ = 0.0f;
  int fps_ = -1;
};

// Where older builds of the port kept their saves.
std::filesystem::path LegacySaveRoot() {
#if defined(_WIN32)
  PWSTR documents = nullptr;
  std::filesystem::path out;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) {
    out = std::filesystem::path(documents) / "nbajam_ofe";
  }
  CoTaskMemFree(documents);
  return out;
#else
  return {};
#endif
}

}  // namespace

class NbajamOfeApp : public rex::app::TitleApp {
 public:
  NbajamOfeApp() : TitleApp("nbajam_ofe", kPPCImageConfig) {}

 protected:
  // What a double-click needs, at the lowest layer above the engine's defaults:
  // the config file and the command line still win.
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    NbaUnpackIfAsked();  // --unpack <file>: extract the game and exit
    if (auto done = TitleApp::OnConfigure(settings); !done) return done;
    const std::filesystem::path home = NbaExeDir();
    NbaAskGamertagOnce(home);  // before the engine reads openjam_online.ini
    const auto title = [&](const char* name, const std::string& value) {
      if (auto done = settings.SetText(rex::SettingLayer::kTitle, name, value); !done) {
        REXLOG_WARN("defaults: {}: {}", name, done.error().message);
      }
    };
    title("title.game_root", home.string());
    title("app.user_root", (home / "saves" / "base").string());
    title("kernel.license_mask", "1");  // the full game, not the trial
    title("gpu.driver", "vulkan");
    title("ui.fullscreen", "false");
    title("ui.title", "NBA JAM: On Fire Edition PC");
    NbaKeyboardDefaults(settings);
    // A mod keeps its own saves. The save folder is fixed once the engine is
    // up, so it is decided here, from the command line, over anything else.
    std::filesystem::path root = home;
    for (const std::string& arg : NbaCommandLine()) {
      for (const char* key : {"--game_data_root=", "--title.game_root="}) {
        if (arg.rfind(key, 0) == 0) root = NbaPathFromUtf8(arg.substr(std::strlen(key)));
      }
    }
    if (!NbaSavePath(root).empty()) {
      const auto saves = NbaSaveRootFor({}, root);
      if (auto done = settings.SetText(rex::SettingLayer::kLock, "app.user_root", saves.string());
          !done) {
        REXLOG_WARN("mods: could not set the save folder: {}", done.error().message);
      }
    }
    return rex::Ok();
  }

  rex::Result<void> OnInit() override {
    NbaModSwapWaitForPredecessor();  // a mod swap: let the old process leave first
    NbaVideoLoadSaved();
    // Each mod plays from its own root and keeps its own saves.
    const std::filesystem::path root =
        NbaPathFromUtf8(rex::cvar::Query<std::string>("game_data_root"));
    NbaModSwapUseRoot(root);
    // A title update beside the game is mounted as UPDATE:.
    std::error_code ec;
    if (rex::cvar::Query<std::string>("update_root").empty() &&
        std::filesystem::is_directory(root / "update", ec)) {
      if (auto done = REX_SETTINGS().SetText("title.update_root", (root / "update").string());
          !done) {
        REXLOG_WARN("update: {}", done.error().message);
      }
    }
    // Bring over saves from older builds, only into the default save folder.
    const auto local = NbaExeDir() / "saves" / "base";
    if (NbaSavePath(root).empty() &&
        NbaPathFromUtf8(rex::cvar::Query<std::string>("user_root")) == local) {
      if (NbaImportLegacySaves(LegacySaveRoot(), local) == NbaSaveMigration::kImported) {
        REXLOG_INFO("saves: imported from Documents; original files retained");
      }
    }
    REXLOG_INFO("mods: game root '{}', saves in '{}'", root.string(),
                rex::cvar::Query<std::string>("user_root"));
    rex::cvar::SetFlagByName("hid_mappings_file",
                             (NbaExeDir() / "gamecontrollerdb.txt").string());
    auto started = TitleApp::OnInit();
    if (!started) return started;
    NbaMouseAttach(&GetInput());
    const rex::ui::OverlayConfig curtain{
        "curtain", {}, [](rex::ui::IUISystem&) -> std::unique_ptr<rex::ui::IDialog> {
          return std::make_unique<Curtain>();
        }};
    if (auto added = GetUI().AddOverlays({&curtain, 1}); added) {
      GetUI().ShowOverlay("curtain", true);
    } else {
      REXLOG_WARN("curtain: {}", added.error().message);
    }
    const rex::ui::OverlayConfig help{
        "controls", {}, [](rex::ui::IUISystem&) { return NbaControlsHelpMake(); }};
    if (auto added = GetUI().AddOverlays({&help, 1}); added) {
      GetUI().ShowOverlay("controls", true);
    } else {
      REXLOG_WARN("controls: {}", added.error().message);
    }
    NbaModPickerFonts(&GetUI().GetFonts());
    const rex::ui::OverlayConfig mods{
        "mods", {}, [](rex::ui::IUISystem&) { return NbaModPickerMake(); }};
    if (auto added = GetUI().AddOverlays({&mods, 1}); added) {
      GetUI().ShowOverlay("mods", true);
    } else {
      REXLOG_WARN("mods: {}", added.error().message);
    }
    const rex::ui::OverlayConfig friends{
        "friends", {}, [](rex::ui::IUISystem&) { return NbaFriendsMake(); }};
    if (auto added = GetUI().AddOverlays({&friends, 1}); added) {
      GetUI().ShowOverlay("friends", true);
    } else {
      REXLOG_WARN("friends: {}", added.error().message);
    }
    return started;
  }

  // Leaving the game from its own menu closes the program, instead of asking
  // whether to restart or exit.
  void OnTitleExit(rex::kernel::TitleExitReason reason) override {
    if (reason == rex::kernel::TitleExitReason::kTitleDataError ||
        reason == rex::kernel::TitleExitReason::kBugCheck) {
      TitleApp::OnTitleExit(reason);
      return;
    }
    ::rex::app::RequestShutdown(0);
  }
};

REX_TITLE_APP(NbajamOfeApp)
