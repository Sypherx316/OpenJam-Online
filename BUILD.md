# OpenJam + online: source to build (Windows and Linux)

Source code only. No game files, mods, binaries or generated code.
Base: OpenJam 1.2.1 by GTTeancum, ported to ReXGlue v0.13.1.

## What is in this folder

| Folder | Contents |
|---|---|
| `openjam/` | The port: `src/`, `minimal/`, `res/`, `tools/`, `templates/`, `tests/`, the project `.toml` files and `CMakeLists.txt` (with Windows and Linux branches). |
| `rexglue-v0.13.1-overlay/` | The ReXGlue v0.13.1 SDK files we changed (online: XAM, XGI, XNet, Live, input, video) and `rexglue-v0.13.1-codegen.patch`. Copy them ON TOP of the SDK. |
| `tools/` | `fixhdr.py` (required step on Linux, see below). |
| `server/` | Account, friends, match and relay server (Python 3, one Linux machine is enough). See `server/INTERNET.md`. |

You supply the game (`default.xex`) from your own legitimate copy. The game's C++ code is generated at build
time and is not distributed.

## 1. ReXGlue SDK v0.13.1 (once)

```
git clone --branch v0.13.1 https://github.com/rexglue/rexglue-sdk.git rexglue-src
cd rexglue-src
git apply ../rexglue-v0.13.1-overlay/rexglue-v0.13.1-codegen.patch
# copy our files on top (keeps the paths):
cp -r ../rexglue-v0.13.1-overlay/src ../rexglue-v0.13.1-overlay/include .      # Linux
#   Windows (PowerShell): Copy-Item -Recurse -Force ..\rexglue-v0.13.1-overlay\src,..\rexglue-v0.13.1-overlay\include .
```

Configure, build and install (Clang + Ninja):

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_INSTALL_PREFIX=<INSTALLED_SDK> -DREXGLUE_USE_VULKAN=ON -DREXGLUE_REGISTER_USER_PACKAGE=OFF
cmake --build build
cmake --install build
```

On Windows, copy `rexgluerd.exe` to `<INSTALLED_SDK>/bin` by hand if the install step does not put it there.

## 2. The port

Put the game at `openjam/Root/default.xex` (the manifest looks for it there). Then:

```
cd openjam
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DREXGLUE_SDK_DIR=<INSTALLED_SDK> -DREXGLUE_SOURCE_DIR=<path to rexglue-src>
cmake --build build --target nbajam_ofe
```

In a fresh copy the first `cmake` configure needs the game code to exist. Generate it before configuring:

```
<INSTALLED_SDK>/bin/rexgluerd codegen nbajam_ofe_manifest.toml
```

The code goes to `generated/` (about 160 MB, several minutes). The build also applies
`tools/fix_vector_aliasing.py` (Python 3 required).

Result: `build/nbajam_ofe` (`.exe` on Windows). Mods and in-match voice are already included.

### Linux package (AppImage)

On Linux, after the game is built in `openjam/build`:

```
python3 -m venv venv && venv/bin/pip install pyinstaller pillow pycryptodome
venv/bin/python openjam/tools/build_manager.py          # NBA JAM Mod Manager Online
bash openjam/tools/build_appimage.sh <INSTALLED_SDK> <AppImage type 2 runtime> dist
```

It needs `squashfs-tools`, `binutils` and `python3-tk`. The script strips the debug data, re-sorts the unwind
table and states in the package README which glibc version the result needs.

## 3. Online

Copy `openjam_online.ini.example` as `openjam_online.ini` next to the executable, set `server=` and, for accounts,
`usuario=` (username) and `clave=` (password). Start the server with `sh server/start_server.sh <public IP>`
(ports in `server/INTERNET.md`).

## Platform status

- **Windows 11 (Clang 23, Visual Studio 2026, Vulkan)**: where everything was developed and tested.
- **Linux (x86_64, Ubuntu 26.04 on WSL2: Clang 21, lld 21, CMake 4.2, Ninja)**: built and run natively (no Wine)
  on a Batocera machine (Vulkan, RX 6400). Steps and pitfalls, in this order:
  1. Packages: `build-essential clang lld cmake ninja-build python3 git` and the `-dev` packages for X11, Wayland,
     Vulkan, ALSA, PulseAudio, udev, dbus, GTK3, SSL and zlib (install any other one the SDK configure step asks for).
  2. SDK: the same steps as section 1. The install step does **not** place the code generator: copy
     `rexglue-src/out/linux-amd64/rexgluerd` to `<INSTALLED_SDK>/bin/`.
  3. Port: the first `cmake` configure fails because `generated/` does not exist yet. Generate it first with
     `<SDK>/bin/rexgluerd codegen nbajam_ofe_manifest.toml`, then configure and build again (`--target nbajam_ofe`).
  4. **Required on Linux: re-sort the unwind table.** With the `large` code model used by the SDK, lld 21 leaves
     the `.eh_frame_hdr` table sorted unsigned while libgcc searches it signed; exception unwinding fails and the
     game closes after about 9 s with `std::terminate`. After building, run it on the executable and **all** the
     `.so` files you will use: `python3 tools/fixhdr.py nbajam_ofe lib*.so*` (repeat after every link).
  5. Run with `LD_LIBRARY_PATH` pointing at the folder with the `.so` files.
  - Windows only (they do nothing on Linux): the mod manager's `--unpack` (`minimal/unpack_013.cpp`) and the
    embedded controls-help images (`minimal/controls_help_013.cpp`, resource in `res/app.rc`).

## Known issues

- Occasional desync in online matches (2 of 14 normal matches); cause not found.
- The `player` table must have exactly 509 rows: with 508, 510 or more the player cards come up empty.
