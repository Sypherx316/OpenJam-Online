// NBA JAM: On Fire Edition - getting the game out of an Xbox Live download.
//
// `nbajam_ofe.exe --unpack <file> --into <folder>` extracts the player's own copy
// and exits. The Mod Manager calls it, and follows progress through
// <folder>/unpacking.txt. Ported from src/unpack_container.cpp: ReXGlue v0.13.1
// reads packages through the file system module.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <rex/filesystem/file_system_factory.h>
#include <rex/filesystem/stfs.h>
#include <rex/module.h>

#include "host.h"

namespace fs = std::filesystem;

namespace {

constexpr size_t kChunk = 8u * 1024u * 1024u;

void Say(bool console, const std::string& line) {
  if (console) {
    std::fputs(line.c_str(), stdout);
    std::fflush(stdout);
  }
}

// The app has not connected its modules this early, so the file system module is
// asked directly.
rex::filesystem::IFileSystemFactory* Files() {
#ifdef _WIN32
  const HMODULE module = LoadLibraryW((NbaExeDir() / L"rexfilesystemrd.dll").c_str());
  if (!module) return nullptr;
  const auto create = reinterpret_cast<rex::CreateInterfaceFn>(
      reinterpret_cast<void*>(GetProcAddress(module, rex::kCreateInterfaceSymbol)));
#else
  void* module = dlopen((NbaExeDir() / "librexfilesystemrd.so").c_str(), RTLD_NOW);
  if (!module) return nullptr;
  const auto create = reinterpret_cast<rex::CreateInterfaceFn>(dlsym(module, rex::kCreateInterfaceSymbol));
#endif
  if (!create) return nullptr;
  using Factory = rex::filesystem::IFileSystemFactory;
  const std::string name(Factory::kInterface.name);
  return static_cast<Factory*>(create(name.c_str(), Factory::kInterface.version));
}

FILE* Create(const fs::path& path, bool text) {
#ifdef _WIN32
  return _wfopen(path.c_str(), text ? L"w" : L"wb");
#else
  return std::fopen(path.c_str(), text ? "w" : "wb");
#endif
}

// A name from inside the package must stay inside the destination.
bool Safe(const fs::path& relative) {
  if (relative.empty() || relative.has_root_path()) return false;
  return std::none_of(relative.begin(), relative.end(),
                      [](const fs::path& part) { return part == ".."; });
}

// Returns the number of files written, or -1.
int Unpack(const fs::path& container, const fs::path& into, bool console) {
  auto* files = Files();
  if (!files) return -1;
  auto opened = files->OpenContainer(container);
  if (!opened) return -1;
  const auto& image = **opened;
  const auto nodes = image.GetNodes();

  const auto is_directory = [](const rex::filesystem::ContainerNode& n) {
    return (static_cast<unsigned>(n.info.attributes) &
            static_cast<unsigned>(rex::filesystem::FileAttributes::kDirectory)) != 0;
  };
  int total = 0;
  for (size_t i = 1; i < nodes.size(); ++i) total += is_directory(nodes[i]) ? 0 : 1;

  std::error_code ec;
  const fs::path note = into / "unpacking.txt";
  std::vector<rex::u8> buffer(kChunk);
  int written = 0, last = -1;
  for (size_t i = 1; i < nodes.size(); ++i) {  // 0 is the root
    const auto& node = nodes[i];
    std::string name = image.GetNodePath(node);
#ifndef _WIN32
    std::replace(name.begin(), name.end(), '\\', '/');  // package paths use backslashes
#endif
    const fs::path relative(NbaPathFromUtf8(name));
    if (!Safe(relative)) return -1;
    const fs::path out = into / relative;
    if (is_directory(node)) {
      fs::create_directories(out, ec);
      continue;
    }
    fs::create_directories(out.parent_path(), ec);
    FILE* f = Create(out, false);
    if (!f) return -1;
    bool ok = true;
    for (rex::u64 at = 0; at < node.info.size;) {
      const size_t want = size_t((std::min<rex::u64>)(kChunk, node.info.size - at));
      const auto got = image.Read(node, at, {buffer.data(), want});
      if (!got || *got == 0 || std::fwrite(buffer.data(), 1, *got, f) != *got) {
        ok = false;
        break;
      }
      at += *got;
    }
    if (std::fclose(f) != 0) ok = false;
    if (!ok) return -1;
    ++written;

    if (FILE* n = Create(note, true)) {
      std::fprintf(n, "%d %d %s\n", written, total, name.c_str());
      std::fclose(n);
    }
    const int pct = total ? written * 100 / total : 0;
    if (pct != last) {
      last = pct;
      Say(console, std::to_string(pct) + "%  " + name + "\n");
    }
  }
  return written;
}

}  // namespace

void NbaUnpackIfAsked() {
  const std::vector<std::string> argv = NbaCommandLine();
  fs::path container, into;
  for (size_t i = 1; i < argv.size(); ++i) {
    if (argv[i] == "--unpack" && i + 1 < argv.size()) {
      container = NbaPathFromUtf8(argv[++i]);
    } else if (argv[i] == "--into" && i + 1 < argv.size()) {
      into = NbaPathFromUtf8(argv[++i]);
    }
  }
  if (container.empty()) return;
  if (into.empty()) into = container.parent_path();

#ifdef _WIN32
  // No console of its own: borrow the one it was started from, if any.
  const bool console = AttachConsole(ATTACH_PARENT_PROCESS) != 0;
  if (console) {
    FILE* attached = nullptr;
    freopen_s(&attached, "CONOUT$", "w", stdout);
  }
#else
  const bool console = true;
#endif

  std::error_code ec;
  fs::create_directories(into, ec);
  const int n = Unpack(container, into, console);
  fs::remove(into / "unpacking.txt", ec);
  if (n < 0) {
    Say(console, "that file is not an Xbox Live container this can read\n");
    std::_Exit(1);
  }
  Say(console, "done: " + std::to_string(n) + " file(s)\n");
  std::_Exit(0);
}
