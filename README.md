# OpenJam Online 2.0

[![downloads](https://img.shields.io/github/downloads/Sypherx316/OpenJam-Online/total?label=downloads)](https://github.com/Sypherx316/OpenJam-Online/releases)

**English** | [Español](README.es.md)

**NBA JAM: On Fire Edition on PC, with online play.**

A community continuation of [OpenJam](https://github.com/GTTeancum/OpenJam) by
**[GTTeancum](https://github.com/GTTeancum)**. Everything you need to install and play is on this
page.

![An online match between two players](screenshots/online-match.jpg)

## What you need

- A PC with **Windows 10 or 11 (64-bit)** or Linux, and a graphics card with a Vulkan driver.
- **Your own copy of NBA JAM: On Fire Edition** from Xbox Live Arcade: one file of about 850 MB,
  with a long name of numbers and letters and **no file extension**. No game files are included.
- About 2 GB of free space, plus about 850 MB for each mod.

Nothing else has to be installed, and you do not need the original OpenJam.

# PlayStation 5 (homebrew): [openjam-online-ps5](https://github.com/Sypherx316/openjam-online-ps5)

**[Download NbaJam-online-Ps5.zip](https://github.com/Sypherx316/OpenJam-Online/raw/main/ps5/NbaJam-online-Ps5.zip)** (jailbroken PS5; installation steps in INSTALL.txt inside the ZIP).

## Install on Windows

1. **[Download OpenJam-Online-2.0-win64.zip](https://github.com/Sypherx316/OpenJam-Online/releases/download/v2.0/OpenJam-Online-2.0-win64.zip)**
2. Right-click the zip, choose **Extract All**, and pick a new folder such as `C:\Games\NBA JAM`.
   Do not use `Program Files`: Windows will not let the game write there.
3. Copy your game file into the root folder, where you see `NBA JAM Mod Manager Online.exe`.
4. Double-click **`NBA JAM Mod Manager Online.exe`** and press **Unpack it**.
5. Press **Play**.

If Windows says it protected your PC, press **More info** and then **Run anyway**: the programs are
not signed.

The game opens in a window. A controller is recommended. Fullscreen and resolution are in
**Options > Settings > Video**.

## Install on Linux

1. **[Download OpenJam-Online-2.0-linux-x86_64.zip](https://github.com/Sypherx316/OpenJam-Online/releases/download/v2.0/OpenJam-Online-2.0-linux-x86_64.zip)**
   and unzip it into a folder of its own.
2. Right-click the `.AppImage`, open **Properties > Permissions** and allow it to run as a program.
3. Run it once. It creates a folder called `NBA JAM` next to itself.
4. Copy your game file into `NBA JAM` and run the AppImage again.
5. Press **Unpack it**, then **Play**.

It needs glibc 2.38 or newer. If it does not start, run it with `--appimage-extract-and-run`. After
unpacking, it starts the game directly; run it with `--manager` to open the Mod Manager.

**Steam Deck** (not tried on a Deck yet): do these steps in Desktop Mode, then in Steam choose
**Games > Add a Non-Steam Game** and pick the `.AppImage`.

## Play online

1. In the Mod Manager, press the **PLAY ONLINE** banner, then **REGISTER**. The web page
   (<https://23.94.131.169/web>) opens.
2. Create your account and type the code sent to your e-mail (check your spam folder).
3. Sign in and press **Download openjam_online.ini**.
4. Back in the Mod Manager, press **Choose my openjam_online.ini** and select that file. It is
   copied to the game and to every mod.
5. Start the game.

Do not share `openjam_online.ini`: it holds your personal game key.

### Invite a friend

1. In the game's main menu, press **X** on a controller (or **F8** on the keyboard).
2. Add your friend, select their name and press **A** or **Enter** to invite them.
3. Your friend opens the same panel and accepts.
4. Pick teams and play.

Each player needs their own account, and both must use the same mod (or none). **Rooms** hold up
to 8 players, with text chat. **Voice chat** (experimental): **F10**, or **Back + right stick
click**.

## Mods (optional)

Mods are not included. They come as `.pkg` files, usually in two parts (`Part_1` and `Part_2`):
keep both in the same folder, press **Install a mod** and pick either one. On the game's main menu,
press **Y** (Triangle, or F9) to choose a mod.

To move to a newer version of OpenJam Online later, press **Update** in the Mod Manager. Your game,
mods, saves and settings stay.

## What changed from OpenJam 1.2.1

**New**

- Online play with accounts, friends, invites and rooms with chat
- Voice chat and Road Trip co-op online (both experimental)
- PLAY ONLINE banner and Update button in the Mod Manager
- Keyboard and mouse controls, with a help screen on F1
- Optional 21:9 ultrawide, on wide screens
- New online text in English and Spanish
- Native Linux package (AppImage)
- Server source code, so anyone can run their own server

**Improved**

- ReXGlue updated from 0.10.0 to 0.13.1
- Better default brightness and color
- The mod list opens with **Y** alone (it was LT+Y) or F9
- The window title shows FPS

**Removed**

- The Refresh Rate option in the Video settings

## Screenshots

| Invite a friend | Online matchup |
|---|---|
| ![Invitation to play from a friend](screenshots/invite.jpg) | ![Matchup screen with both players](screenshots/matchup.jpg) |

| Friends panel (F8) | Mod Manager with PLAY ONLINE |
|---|---|
| ![Friends panel with a friend online](screenshots/friends-panel.jpg) | ![Mod Manager with the PLAY ONLINE banner](screenshots/mod-manager-online.png) |

| Room with chat | Keyboard for controller players |
|---|---|
| ![Room with two players and its chat](screenshots/room.png) | ![On-screen keyboard in the room chat](screenshots/chat-keyboard.png) |

![A match in ultrawide](screenshots/match-ultrawide.jpg)

*The mods shown are community mods and are not included.*

## Problems

- **The game does not go online:** check that `openjam_online.ini` is next to the game program
  (Linux: inside `NBA JAM`) with exactly that name. Downloading a new one makes the old one stop
  working. Do not rename the words inside it (`usuario` is your username, `clave` your key).
- **Something crashed:** report it with the newest file in `logs/`, your system and graphics card.
  Never include `openjam_online.ini`.

## Known limits

Online play is **experimental** and has been tested between a few machines only.

- An occasional desync can end a match; the cause is not known.
- Road Trip co-op and voice chat have had little testing.
- On Linux, a full online match has not been tested.
- Some messages from the public server are still in Spanish.
- The game's original menus and commentary are in English.

## Extra settings

Set these environment variables if you want to change the defaults:

| Variable | Values | What it does |
|---|---|---|
| `OPENJAM_LANG` | `en` or `es` | Language of the text added by OpenJam Online. |
| `OPENJAM_GAMMA` | 0 to 3 | Brightness (default 1). |
| `OPENJAM_INTENSIDAD` | 0 to 10 | Color strength (default 3). |

## The story and credits

**[GTTeancum](https://github.com/GTTeancum)** brought NBA JAM: On Fire Edition to PC, made its mods
work, took it to Linux and shared all the source. It is not an emulator: the game's code is
recompiled to run natively. Sypherx316 added ultrawide to that project
([pull request #24](https://github.com/GTTeancum/OpenJam/pull/24)), then asked to continue it with
online play. GTTeancum answered:

> Absolutely. I'm all for someone continuing things!

If you enjoy OpenJam Online, go and star the [original OpenJam](https://github.com/GTTeancum/OpenJam).

- **GTTeancum**: creator of OpenJam, the port this project stands on.
- **[Sypherx316](https://github.com/Sypherx316)**: ultrawide and OpenJam Online.
- **[ReXGlue](https://github.com/rexglue/rexglue-sdk)**: the recompilation SDK.
- **johnz1** and the PS3 modding community: the mods that keep this game alive.

**For developers:** [build the game](BUILD.md) or [run your own server](server/INTERNET.md).

Not affiliated with or endorsed by EA, the NBA, or Microsoft. For preservation and educational
purposes.
