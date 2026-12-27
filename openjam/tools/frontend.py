#!/usr/bin/env python3
"""Put this port's main menu into a game root.

The stock main menu is built for a console that is still online: four text
entries, then a row of five icons for party sessions, leaderboards,
achievements, help and exit, and a JAMnet panel. Three of those icons lead
nowhere any more.

What this leaves instead is six text entries - JAM NOW, ROAD TRIP, ONLINE
ARENA, HOW TO PLAY, OPTIONS, EXIT GAME. The JAMnet panel is left exactly as
shipped: it shows the online leaderboards, and the list of installed mods is
drawn over it on the main menu by src/mod_picker.cpp. Drawing it inside the
panel's own movie covered the leaderboard everywhere else the panel appears.

Nothing here is a new screen. Every change is made inside the game's own
files, and under the one rule that makes editing them safe: no length ever
changes. Entries are rewritten inside their own bytecode and the words come from the
language database, rewritten in place. See tools/apt.py and tools/locdb.py.

Usage:
    python tools/frontend.py <game root>
    python tools/frontend.py <game root> --mods <DLC folder> --active <mod id>
"""

import argparse
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import apt
import locdb

MENU = "data/xenon/fe/bounce/screens/menus/mainmenu.ast"
PANEL = "data/xenon/fe/bounce/components/jamnet/jamfeed.ast"
STRINGS = "data/xenon/loc/{}.db"
DEFAULT_LANGUAGE = "eng_us"

# And the footer's name for the Y button, which used to open the storefront.
# It takes the left trigger as well, so that a restart cannot happen by
# accident in a match - see src/mod_swap.cpp for why the runtime cannot simply
# tell which screen is up, and why the second input is not Back.
FOOTER_Y = ("TXT_DOWNLOAD_CONTENT", "Choose a mod (+LT)")

# And one button taken off it: Share the Shove! recommended the game to a
# friend over Xbox Live.
FOOTER_DROP = "CODE_SQUARE"

# Room for a longer string is borrowed from the online lobby's strings, which
# the port never shows. See LocDb.space.
def expendable(token):
    return token.startswith("OSDK_OL")


# Where a root keeps the three files this rewrites, exactly as they arrived.
#
# The rewrite is not something that can be done twice: it takes the dead Xbox
# Live entries out of the menu and puts the mod list in the panel, and run
# again it finds neither of the things it is looking for. But it does have to
# be done again - every time a mod is installed or removed, every other root's
# list is out of date - so each root keeps the originals and starts from them.
ORIGINALS = "ui.original"
READY = "menu-v1"


def asset_paths(language=DEFAULT_LANGUAGE):
    return MENU, PANEL, STRINGS.format(language)


def original_path(root, path):
    return Path(root) / ORIGINALS / Path(path).name


def is_ready(root):
    root = Path(root)
    return ((root / ORIGINALS / READY).is_file()
            and all((root / p).is_file() for p in asset_paths()))


def apply(root, mods=(), active=None, language=DEFAULT_LANGUAGE):
    """Rewrite one game root's menu, panel and text. Returns what it did."""
    root = Path(root)
    paths = [root / p for p in asset_paths(language)]
    for p in paths:
        if not p.is_file():
            raise SystemExit("%s: not a game root (no %s)" % (root, p.name))

    # Finish all three rewrites before changing any game file. A malformed
    # asset must not leave setup with only part of the new screen. Replacing
    # the files also keeps writes out of a mod's hard links to the base game.
    backup = root / ORIGINALS
    backup.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".menu-", dir=backup) as work:
        sources, outputs = [], []
        for path in paths:
            source = original_path(root, path)
            if not source.is_file():
                copy = Path(work) / "stock"
                shutil.copy2(path, copy)
                copy.replace(source)
            sources.append(source)
            outputs.append(Path(work) / path.name)
        done = rewrite(sources, outputs, mods, active)
        for output, path in zip(outputs, paths):
            output.replace(path)
    if language == DEFAULT_LANGUAGE:
        (backup / READY).touch()
    return done


def rewrite(sources, outputs, mods, active):
    menu, panel, strings = sources
    done = []

    scr = apt.Screen(str(menu))
    _log, rows = apt.rebuild_menu(scr)
    apt.drop_helpbar_entry(scr, FOOTER_DROP)
    scr.save(str(outputs[0]))
    done.append("main menu: %d icons out, %d rows of text"
                % (len(apt.DEAD_XBOX_LIVE) + len(apt.AS_TEXT),
                   len([r for r in rows if r["array"] == 2])))

    # Copied as it came, which also puts it back in a root an earlier version
    # had drawn the mod list into.
    shutil.copyfile(panel, outputs[1])
    done.append("panel: as shipped")

    db = locdb.LocDb(str(strings))
    for token, text in apt.RETEXT + (FOOTER_Y,):
        db.set(token, text, expendable=expendable)
    db.save(str(outputs[2]))
    done.append("text: %d strings" % (len(apt.RETEXT) + 1))
    return done


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("root", help="the game root to rewrite")
    ap.add_argument("--mods", metavar="DLC", help="a DLC folder to list")
    ap.add_argument("--active", metavar="ID", help="the mod this root has applied")
    ap.add_argument("--language", default=DEFAULT_LANGUAGE)
    args = ap.parse_args(argv)

    mods = []
    if args.mods:
        for m in sorted(Path(args.mods).glob("*/manifest.json")):
            mods.append(json.loads(m.read_text(encoding="utf-8")))
    for line in apply(args.root, mods, args.active, language=args.language):
        print("  " + line)
    print("  %s" % args.root)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
