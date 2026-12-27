# OpenJam Online 2.0

**English** | [Español](README.es.md)

**NBA JAM: On Fire Edition on PC, with online play.**

OpenJam Online is a community continuation of [OpenJam](https://github.com/GTTeancum/OpenJam),
the native PC port created by **[GTTeancum](https://github.com/GTTeancum)**. It is based on
OpenJam 1.2.1, the final release of the original project.

No game files are included. You need your own copy of NBA JAM: On Fire Edition
(Xbox Live Arcade).

![An online match between two players](screenshots/online-match.jpg)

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

*Screenshots from OpenJam Online 2.0 on Windows. The mods shown are community mods and are not
included.*

## Thank you, GTTeancum

This project exists because of **[GTTeancum](https://github.com/GTTeancum)**. They brought NBA JAM:
On Fire Edition to PC, made its mods work, took it to Linux, shared all the source, and then gave
their blessing for others to carry it on. Everything here is built on that work. If you enjoy
OpenJam Online, go and star the [original OpenJam](https://github.com/GTTeancum/OpenJam).

## The story

### Chapter 1: GTTeancum brings the game to PC

GTTeancum built OpenJam with [ReXGlue](https://github.com/rexglue/rexglue-sdk): the original
PowerPC code is statically recompiled to C++ and compiled for x86-64. It is not an emulator.

| Release | What it brought |
|---|---|
| [v1.0](https://github.com/GTTeancum/OpenJam/releases/tag/v1.0) | The game running natively on Windows, the Mod Manager, PS3 mods with an in-game chooser, first-run setup from your own copy. |
| [v1.1](https://github.com/GTTeancum/OpenJam/releases/tag/v1.1) | Native Linux build, a Video tab inside the game's own settings, working saves kept separate per mod, announcer fixed in mods, Steam Deck support through Proton. |
| [v1.2](https://github.com/GTTeancum/OpenJam/releases/tag/v1.2) | Vulkan by default, output up to 3840x2160 with 1x-3x render scale, portable saves, broader controller support. |
| [v1.2.1](https://github.com/GTTeancum/OpenJam/releases/tag/v1.2.1) | Exit Game in the main menu, refresh rate option and fixes. The final OpenJam release. |

### Chapter 2: ultrawide

Sypherx316, who had waited a long time to play this game again, added an optional 21:9
ultrawide view that widens the camera instead of stretching the picture, along with video
setting fixes. GTTeancum merged it into OpenJam in
[pull request #24](https://github.com/GTTeancum/OpenJam/pull/24).

### Chapter 3: OpenJam Online

With no further OpenJam releases planned, Sypherx316 asked to continue the project with online
play. GTTeancum agreed in the same [pull request](https://github.com/GTTeancum/OpenJam/pull/24):

> Absolutely. I'm all for someone continuing things!

## What is new in 2.0

- **Fast connection** to the online server (no 20 second wait).
- **Online play** through the "SERVER OPENJAM" account server.
- **Accounts** created on the web and confirmed by an e-mail code. The game folder holds a
  personal game key, not your password.
- **PLAY ONLINE banner** in **NBA JAM Mod Manager Online** (Windows and Linux): it opens the web page and copies your
  `openjam_online.ini` to the game folder and every installed mod.
- **Friends, invites and rooms** inside the game: F8, or RB+X on a controller in the main menu.
- **Voice chat**: F10, or Back + right stick click.
- **Road Trip co-op online** (experimental).
- **Mods online**: the Mod Manager gives the active mod its online settings. All players must
  use the same mod, or none.
- **Ultrawide** takes effect only on wide screens (aspect ratio 2.2 or more). On other screens
  the game stays at 16:9, even with the setting on.
- **ReXGlue v0.13.1** (the original used v0.10.0).
- **Linux AppImage** with a graphical Mod Manager (needs glibc 2.38 or newer and a Vulkan
  driver). Not yet tried on a Steam Deck.
- The **server source** is included, so anyone can run their own.

## Playing

1. Download the Windows or Linux package from Releases and follow its `README.txt`.
2. To play online, open <https://23.94.131.169/web>, create your account, and download
   `openjam_online.ini` into the game folder.

Without that file the game does not use the network.

## How to play online

1. **Invite a friend.** Open the friends panel (F8, or RB+X in the main menu), add your friend,
   select their name and press A or Enter.
2. **Accept.** Your friend gets a notice, opens the panel (RB+X or F8) and accepts.
3. **Pick teams** and play. Each player needs their own account.
4. **Rooms** hold up to 8 players, with a text chat. Controller players type with the on-screen
   keyboard.
5. **Mods:** everyone must use the same one, or none. LT+Y on the main menu opens the mod list.

## Language

The text added by OpenJam Online (friends panel, invitations, mod list, notices and the Mod Manager) is in
Spanish when your system is in Spanish, and in English otherwise. The account page follows your browser's
language. Set `OPENJAM_LANG=es` or `OPENJAM_LANG=en` to choose it yourself. The game's original menus stay
in English.

## Brightness and color

Two environment variables change the picture:

| Variable | Values | What it does |
|---|---|---|
| `OPENJAM_GAMMA` | 0 to 3 | Brightness (display type reported to the game). |
| `OPENJAM_INTENSIDAD` | 0 to 10 | Stronger colors; 0 leaves the image as the game sends it. |

Builds made from this source use brightness 1 and color 3 by default.

## Steam Deck

The Deck runs SteamOS, which is Linux, so use the **Linux** package. **It has not been tried on a
Steam Deck yet**; reports are welcome.

1. Hold the power button and choose **Switch to Desktop**.
2. Unzip the Linux package into a folder of its own, for example `/home/deck/Games/OpenJam`.
3. Right-click the `.AppImage`, open **Properties > Permissions** and allow it to run as a
   program.
4. Open it once. It creates an `NBA JAM` folder next to itself.
5. Copy your game file (about 850 MB, no extension) into that folder and open the AppImage
   again. In **NBA JAM Mod Manager Online**, press **Unpack it**, then **Play**. The right trackpad
   works as the mouse.
6. To play from Gaming Mode: in Steam, choose **Games > Add a Non-Steam Game to My Library**,
   browse to the `.AppImage` and add it.
7. To reopen the Mod Manager later, run the AppImage with `--manager`, or add `--manager`
   temporarily to the game's launch options in Steam.

For online play, create your account in the Desktop Mode web browser and put
`openjam_online.ini` in the `NBA JAM` folder.

The Deck screen is 1280x800, so ultrawide stays off.

## FAQ

**Where do I get the game?** It is not included and nobody here can send it to you. You need your
own Xbox Live Arcade copy: one file of about 850 MB with no extension.

**Where do I get mods?** They are not included. They are made by the PS3 modding community.

**Windows says it protected my PC.** The programs are not signed. Press **More info**, then
**Run anyway**. You can check the download against its `.sha256` file.

**The game does not go online.** Check that `openjam_online.ini` is next to the game program
(Linux: inside the `NBA JAM` folder) and has exactly that name. Downloading a new one from the
website makes the old one stop working.

**I did not get the sign-up e-mail.** Look in your spam folder.

**Why are some words in `openjam_online.ini` in Spanish?** `usuario` means username and `clave`
means key. They are part of how the game talks to the server, so do not rename them.

**We cannot join each other.** Both players need their own account and the same mod (or none).

**Something crashed.** Attach the newest file in `logs/` (and `crash_stack.txt` if there is one)
to your report, and say your system and graphics card. Remove your `openjam_online.ini`: never
share it.

## Known limits

Online is **experimental**. It has been tested between a few machines only.

- An occasional desync can end a match; the cause is not known.
- Road Trip co-op has not had a long test.
- Linux has had much less testing than Windows. The package starts, connects, shows the friends
  panel and the mod list on Batocera, but a full online match with it has not been tested.
- Voice chat has not been confirmed to carry sound between two machines.
- Some messages from the public server are still in Spanish until the server is updated.
- The game's original menus and commentary are in English.
- Ultrawide was played on a 3440x1440 screen; the later wide-screen detection has not been
  tried on one.

## Building and hosting

- [BUILD.md](BUILD.md): build the game port for Windows and Linux.
- [server/INTERNET.md](server/INTERNET.md): run your own server.
- [openjam/BUILDING.md](openjam/BUILDING.md) and [openjam/README.md](openjam/README.md): the
  original OpenJam documentation by GTTeancum.

## Credits

- **[GTTeancum](https://github.com/GTTeancum)**: creator of OpenJam, the port this project
  stands on.
- **[Sypherx316](https://github.com/Sypherx316)**: ultrawide and OpenJam Online.
- **[ReXGlue](https://github.com/rexglue/rexglue-sdk)**: the recompilation SDK.
- **johnz1** and the PS3 modding community: the mods that keep this game alive.

Not affiliated with or endorsed by EA, the NBA, or Microsoft. For preservation and educational
purposes.
