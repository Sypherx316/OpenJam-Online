OpenJam Online 2.0 - based on OpenJam 1.2.1 by GTTeancum
https://github.com/GTTeancum/OpenJam

NBA JAM: On Fire Edition - OpenJam (native Linux x86_64, experimental)
=======================================================================

This does not include the game. You need your own copy.

1. Put the AppImage in a folder of its own (somewhere you can write).
2. Make it executable:  chmod +x OpenJam-*.AppImage
3. Run it once. It creates a folder "NBA JAM" next to itself and tells you what
   is missing.
4. Put your Xbox Live game file (about 850 MB, no file extension) in that
   "NBA JAM" folder and run the AppImage again. NBA JAM Mod Manager Online opens: press
   "Unpack it". When it finishes, "Play" starts the game.

To open NBA JAM Mod Manager Online later (mods, default root):
    ./OpenJam-*.AppImage --manager
Once the game is unpacked, running the AppImage without options starts the game.

Needs a Vulkan driver (Mesa RADV/ANV or NVIDIA). If your system cannot run
AppImages (no FUSE), start it with:  ./OpenJam-*.AppImage --appimage-extract-and-run

Saves, settings and logs are kept in the "NBA JAM" folder.

STEAM DECK (not tried on a Deck yet)
1. Switch to Desktop Mode and unzip into a folder of its own.
2. Right-click the AppImage, Properties > Permissions, allow it to run as a program.
3. Follow the steps above. The right trackpad works as the mouse.
4. Gaming Mode: in Steam, Games > Add a Non-Steam Game, and pick the AppImage.
Needs glibc @GLIBC@ or newer. The 1280x800 screen keeps the game at 16:9.

LANGUAGE
--------

What OpenJam Online adds (friends panel, invitations, mod list, notices and the
Mod Manager) is in Spanish when the system is in Spanish (LANG), and in English
otherwise. The game's original menus stay in English. To choose it yourself, set
the environment variable OPENJAM_LANG to es or en.

PICTURE
-------

Brightness 1 and color 3 are the defaults. OPENJAM_GAMMA (0 to 3) and
OPENJAM_INTENSIDAD (0 to 10) change them.

ONLINE
------

The Mod Manager has a PLAY ONLINE banner that does steps 1 to 3 for you.

Online play goes through the account server "SERVER OPENJAM". To play online:

1. Open https://23.94.131.169/web in a web browser and create your account.
   A code is sent to your email to finish.
2. Sign in on that page and press "Download openjam_online.ini".
3. Put that file in the game folder, next to the game program. Its name must be
   exactly openjam_online.ini.
4. Start the game. Friends, invites and rooms: F8, or RB+X on the controller in
   the main menu. Voice: F10, or Back + right stick click, cycles microphone
   open, listen only, and off.

The file holds a game key made for you, not your password. Do not share it.
Downloading it again makes a new key and the old file stops working.
Without this file the game does not use the network.

Every player needs their own account, and both players must use the same mod
(or both none). Online is experimental: it has been tested between a few
machines only, and an occasional desync can end a match.
