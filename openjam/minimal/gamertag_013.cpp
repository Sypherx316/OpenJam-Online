// First online run: asks for the GamerTag and stores it in gamertag.txt next to the exe.
// "Not now" keeps the automatic name (the Steam name) and asks again next time.
// On Linux/Mac there is no window: write the name by hand in gamertag.txt.

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#include "lang.h"

#include <cstdlib>

namespace {

constexpr int kEditId = 100;
constexpr size_t kMaxLength = 15;

struct Prompt {
  HWND edit = nullptr;
  std::string name;
  bool done = false;
};

// Like on Xbox: starts with a letter; letters, numbers and spaces; up to 15.
bool ValidName(const std::string& s) {
  const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  if (s.empty() || s.size() > kMaxLength || !letter(s[0])) return false;
  for (char c : s) {
    if (!letter(c) && !(c >= '0' && c <= '9') && c != ' ') return false;
  }
  return true;
}

LRESULT CALLBACK PromptProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* prompt = reinterpret_cast<Prompt*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_COMMAND && prompt) {
    if (LOWORD(wparam) == IDCANCEL) {
      prompt->done = true;
      return 0;
    }
    if (LOWORD(wparam) == IDOK) {
      wchar_t wide[64] = {};
      GetWindowTextW(prompt->edit, wide, 64);
      std::string text;
      for (const wchar_t* c = wide; *c; ++c) text += *c < 128 ? static_cast<char>(*c) : '?';
      const size_t first = text.find_first_not_of(' ');
      text = first == std::string::npos
                 ? std::string()
                 : text.substr(first, text.find_last_not_of(' ') - first + 1);
      if (!ValidName(text)) {
        MessageBoxW(window,
                    NbaSpanish() ? L"Usa de 1 a 15 caracteres: letras (sin acentos), números y espacios.\n"
                                   L"Debe empezar con una letra."
                                 : L"Use 1 to 15 characters: letters (no accents), numbers and spaces.\n"
                                   L"It must start with a letter.",
                    L"Gamertag", MB_OK | MB_ICONINFORMATION);
        SetFocus(prompt->edit);
        return 0;
      }
      prompt->name = text;
      prompt->done = true;
      return 0;
    }
  }
  if (message == WM_CLOSE && prompt) {
    prompt->done = true;
    return 0;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

std::string AskName() {
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSW cls{};
  cls.lpfnWndProc = PromptProc;
  cls.hInstance = instance;
  cls.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
  cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
  cls.lpszClassName = L"OpenJamGamertag";
  RegisterClassW(&cls);

  HDC screen = GetDC(nullptr);
  const int dpi = GetDeviceCaps(screen, LOGPIXELSY);
  ReleaseDC(nullptr, screen);
  const auto px = [dpi](int v) { return MulDiv(v, dpi, 96); };

  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
  RECT area{0, 0, px(360), px(140)};
  AdjustWindowRect(&area, style, FALSE);
  const int width = area.right - area.left, height = area.bottom - area.top;
  HWND window = CreateWindowExW(0, cls.lpszClassName, NbaSpanish() ? L"NBA JAM - Tu Gamertag" : L"NBA JAM - Your Gamertag", style,
                                (GetSystemMetrics(SM_CXSCREEN) - width) / 2,
                                (GetSystemMetrics(SM_CYSCREEN) - height) / 2, width, height,
                                nullptr, nullptr, instance, nullptr);
  if (!window) return {};

  Prompt prompt;
  SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&prompt));
  const HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  const auto add = [&](const wchar_t* cls_name, const wchar_t* text, DWORD extra, int x, int y,
                       int w, int h, int id) {
    HWND control = CreateWindowExW(0, cls_name, text, WS_CHILD | WS_VISIBLE | extra, px(x), px(y),
                                   px(w), px(h), window,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance,
                                   nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return control;
  };
  add(L"STATIC", NbaSpanish() ? L"Elige el nombre que usarás en línea (máx. 15):"
                             : L"Choose the name you will use online (max 15):", 0, 20,
      16, 320, 32, 0);
  prompt.edit = add(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 20, 54, 320, 26, kEditId);
  SendMessageW(prompt.edit, EM_SETLIMITTEXT, kMaxLength, 0);
  add(L"BUTTON", NbaSpanish() ? L"Aceptar" : L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 150, 98, 90, 28, IDOK);
  add(L"BUTTON", NbaSpanish() ? L"Ahora no" : L"Not now", WS_TABSTOP, 250, 98, 90, 28, IDCANCEL);

  ShowWindow(window, SW_SHOW);
  SetForegroundWindow(window);
  SetFocus(prompt.edit);
  MSG message;
  while (!prompt.done && GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageW(window, &message)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }
  DestroyWindow(window);
  return prompt.name;
}

}  // namespace
#endif

// With a server account (server= and usuario=) the in-game name must be the account
// name: the server describes the player by it, and the game crashes if they differ.
static std::string AccountName(const std::filesystem::path& exe_dir) {
  std::ifstream ini("openjam_online.ini");
  if (!ini) ini.open(exe_dir / "openjam_online.ini");
  std::string server, user;
  for (std::string line; std::getline(ini, line);) {
    const auto eq = line.find('=');
    if (eq == std::string::npos || line[0] == '#' || line[0] == ';') continue;
    const auto trim = [](const std::string& v) {
      const char* ws = " \t\r\n\"'";
      const auto b = v.find_first_not_of(ws);
      return b == std::string::npos ? std::string() : v.substr(b, v.find_last_not_of(ws) - b + 1);
    };
    const std::string key = trim(line.substr(0, eq));
    if (key == "server") server = trim(line.substr(eq + 1));
    else if (key == "usuario") user = trim(line.substr(eq + 1));
  }
  if (const char* e = std::getenv("OPENJAM_SERVER")) server = e;
  return server.empty() ? std::string() : user.substr(0, 15);
}

void NbaAskGamertagOnce(const std::filesystem::path& exe_dir) {
  // First time: always asked (does not depend on openjam_online.ini or server=) and the
  // name is kept in gamertag.txt next to the exe. The engine receives it through OPENJAM_GAMERTAG, which
  // online_config.cpp already reads. On Linux nbajam.sh writes it.
  if (std::getenv("OPENJAM_GAMERTAG")) return;
  if (const std::string account = AccountName(exe_dir); !account.empty()) {
#if defined(_WIN32)
    _putenv_s("OPENJAM_GAMERTAG", account.c_str());
#else
    setenv("OPENJAM_GAMERTAG", account.c_str(), 0);
#endif
    return;
  }
  const auto file = exe_dir / "gamertag.txt";
  std::string name;
  {
    std::ifstream in(file, std::ios::binary);
    std::getline(in, name);
    while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
  }
#if defined(_WIN32)
  if (name.empty()) {
    name = AskName();
    if (name.empty()) return;  // "Not now": automatic name y se vuelve a preguntar
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << name << "\r\n";
  }
  _putenv_s("OPENJAM_GAMERTAG", name.c_str());
#else
  if (!name.empty()) setenv("OPENJAM_GAMERTAG", name.c_str(), 0);
#endif
}
