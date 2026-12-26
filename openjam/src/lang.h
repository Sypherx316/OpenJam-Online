// Language of the text this port draws: Spanish when the system is in Spanish, English otherwise.
// OPENJAM_LANG=es or OPENJAM_LANG=en overrides the system.
#pragma once

#include <cstdlib>
#include <initializer_list>

#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned short __stdcall GetUserDefaultUILanguage(void);
#endif

inline bool NbaSpanish() {
  static const bool spanish = [] {
    const char* v = std::getenv("OPENJAM_LANG");
    if (!v || !*v) {
#ifdef _WIN32
      return (GetUserDefaultUILanguage() & 0x3ff) == 0x0a;  // LANG_SPANISH
#else
      for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        v = std::getenv(name);
        if (v && *v) break;
      }
#endif
    }
    return v && (v[0] == 'e' || v[0] == 'E') && (v[1] == 's' || v[1] == 'S');
  }();
  return spanish;
}

// Text in the player's language. Values that go to the server or are compared in code stay in English.
inline const char* Tr(const char* en, const char* es) { return NbaSpanish() ? es : en; }
