#!/usr/bin/env python3
"""Installing a mod into a staged game, from the player's side.

tools/dlc.py is the workshop version of this: it works from the extracted
disc, a folder of imported mods and a build directory, and it rebuilds
everything every time. That is right for developing the port and wrong for
somebody who has the game folder and a mod they downloaded.

This does the same job with only what a player has:

    NBA JAM On Fire Edition PC/     <- the game folder, and the base game
        default.xex, data/          <- what a new mod is built on top of
        mods/<id>/                  <- one folder per mod, built here
        saves/<id>/                 <- kept apart, per mod
        mods.list                   <- every root lists all of them

Installing is: open the package, lay down a copy of the base game, write the
mod's files over it - converting the artwork on the way - give the front end
this port's mod list, and tell every root about the new one.

The copy is made of hard links, so a mod costs what its own files cost rather
than another four gigabytes.
"""

import glob
import os
import re
import shutil
import subprocess
import time
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ast_repack
from uilang import tr
import commentary
import frontend
import roster_update

# CREATE_NO_WINDOW: keeps a console from flashing over the window. Windows
# only; elsewhere subprocess refuses any value but 0.
NO_WINDOW = 0x08000000 if os.name == "nt" else 0
# The game's program beside it.
GAME_EXE = "nbajam_ofe.exe" if os.name == "nt" else "nbajam_ofe"

HERE = Path(__file__).resolve().parent

# Things in the game folder that are not the game: they must not be copied
# into a mod's root, or each mod would carry a copy of every other one.
NOT_THE_GAME = {"mods", "saves", "logs", "ui", "metadata", "mods.list",
                "saves.path", "crash_stack.txt", "hooks.txt", "Installation Files",
                frontend.ORIGINALS}
NOT_THE_GAME_SUFFIX = (".exe", ".dll", ".log", ".pdb", ".pkg")

# PS3-only files, the archive that is platform code rather than data, and all
# of the audio, which is in the PS3's sound format and would leave the
# announcer silent. Same list dlc.py imports with, and for the same reasons.
SKIP_SUFFIXES = (".gtf",)
SKIP_PATTERNS = (
    re.compile(r"^xenon/saveload/"),
    re.compile(r"^xenon/genbigs/rend_misc_big\.ast$"),
    re.compile(r"^xenon/bigs/audio/"),
    re.compile(r"^xenon/audio/"),
)

SAVE_DIR = "saves"
SAVE_MARKER = "saves.path"
MODS_DIR = "mods"
MOD_LIST = "mods.list"
BASE = "base"
ABOUT = "mod.txt"


def slugify(text):
    s = re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")
    return s or "mod"


def find_container(folder):
    """The Xbox Live download in this folder, or None.

    What a player has before anything is unpacked is one file with no
    extension and a long hexadecimal name, the best part of a gigabyte. That
    is what this looks for; the game itself checks the header before it
    believes any of it.
    """
    folder = Path(folder)
    if not folder.is_dir():
        return None
    best = None
    for child in sorted(folder.iterdir()):
        if not child.is_file() or child.suffix:
            continue
        try:
            if child.stat().st_size < 40 * 1024 * 1024:
                continue
        except OSError:
            continue
        name = child.name
        if len(name) >= 16 and all(c in "0123456789abcdefABCDEF" for c in name):
            return child
        best = best or child
    return best


def game_env(game):
    """Environment for starting the game: on Linux its libraries sit beside it."""
    if os.name == "nt":
        return None
    env = dict(os.environ)
    # A packaged manager points LD_LIBRARY_PATH at its own files; undo that.
    before = env.pop("LD_LIBRARY_PATH_ORIG", None)
    if before is None and not getattr(sys, "frozen", False):
        before = env.get("LD_LIBRARY_PATH")
    env["LD_LIBRARY_PATH"] = str(Path(game).resolve()) + (":" + before if before else "")
    return env


def unpack_container(game_exe, container, into, say=print, progress=None):
    """Get the game out of an Xbox Live download. Returns True when it worked.

    The reading is done by the game itself - it carries the container reader
    already, and there is no sense writing a second one here. It reports how
    far along it is in a file beside the game, which is what is watched.
    """
    note = Path(into) / "unpacking.txt"
    if note.exists():
        note.unlink()
    say(tr("Unpacking your copy of the game. This takes a minute.", "Desempaquetando tu copia del juego. Tarda un momento."))
    proc = subprocess.Popen(
        [str(game_exe), "--unpack", str(container), "--into", str(into)],
        env=game_env(Path(game_exe).parent), creationflags=NO_WINDOW)
    while proc.poll() is None:
        time.sleep(0.25)
        try:
            done, total, name = note.read_text(encoding="utf-8").split(" ", 2)
            if progress:
                progress(int(done), int(total))
            say(tr("Unpacking ", "Desempaquetando ") + name.strip())
        except Exception:                            # noqa: BLE001
            pass
    if note.exists():
        note.unlink()
    if proc.returncode != 0 or not is_game_folder(into):
        return False
    prepare_base_game(into, say)
    say(tr("Unpacked.", "Desempaquetado."))
    return True


def is_download(path):
    """The Xbox Live download itself: an installer file, not part of the game."""
    name = path.name
    return (path.is_file() and not path.suffix and len(name) >= 16
            and all(c in "0123456789abcdefABCDEF" for c in name)
            and path.stat().st_size >= 40 * 1024 * 1024)


def package_parts(pkg):
    """A downloaded package and the other parts that sit beside it."""
    pkg = Path(pkg)
    if not (pkg.is_file() and pkg.suffix.lower() == ".pkg"):
        return []
    m = re.match(r"(.*)-Part_\d+\.pkg$", pkg.name, re.IGNORECASE)
    if not m:
        return [pkg]
    return sorted(pkg.parent.glob(glob.escape(m.group(1)) + "-Part_*.pkg")) or [pkg]


def discard(paths):
    """Send files to the Recycle Bin (delete them where there is none)."""
    paths = [Path(p).resolve() for p in paths]
    if os.name != "nt":
        for path in paths:
            path.unlink()
        return
    import ctypes
    from ctypes import wintypes

    class FileOp(ctypes.Structure):
        _fields_ = [("hwnd", wintypes.HWND), ("wFunc", wintypes.UINT), ("pFrom", ctypes.c_void_p),
                    ("pTo", ctypes.c_void_p), ("fFlags", wintypes.WORD), ("fAborted", wintypes.BOOL),
                    ("mappings", ctypes.c_void_p), ("title", ctypes.c_wchar_p)]

    names = ctypes.create_unicode_buffer("\0".join(map(str, paths)) + "\0")
    # delete, to the bin, no second question; still warn if it would be gone for good
    op = FileOp(None, 3, ctypes.cast(names, ctypes.c_void_p), None, 0x40 | 0x10 | 0x4 | 0x4000, False, None, None)
    code = ctypes.windll.shell32.SHFileOperationW(ctypes.byref(op))
    if code or op.fAborted:
        raise OSError(tr("could not delete (code %s)", "no se pudo borrar (código %s)") % code)


def is_game_folder(path):
    path = Path(path)
    return (path / "default.xex").is_file() and (path / "data").is_dir()


def rel_files(root):
    for dirpath, _dirs, names in os.walk(root):
        for name in names:
            p = Path(dirpath) / name
            yield p, p.relative_to(root).as_posix()


def base_game_files(game):
    """Everything in the game folder that belongs to the game itself."""
    game = Path(game)
    rewritten = set(frontend.asset_paths())
    for child in sorted(game.iterdir()):
        if child.name in NOT_THE_GAME or is_download(child):
            continue
        if child.is_file():
            if child.suffix.lower() in NOT_THE_GAME_SUFFIX:
                continue
            yield child, child.name
        elif child.is_dir():
            for p, rel in rel_files(child):
                rel = child.name + "/" + rel
                if rel in rewritten:
                    # The new mod needs its own originals, including any
                    # overrides it brings. Do not clone the base's rewritten
                    # menu or the backup directory that belongs only to it.
                    stock = frontend.original_path(game, p)
                    if stock.is_file():
                        p = stock
                yield p, rel


def link_or_copy(src, dst):
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def map_path(rel):
    """PS3 data path -> this build's data path."""
    return rel.replace("ps3/", "xenon/", 1) if rel.startswith("ps3/") else rel


def unpack_here(pkg, into, say):
    """A PS3 package opened into a folder. Returns the tree inside it.

    The extractor is imported and called rather than run as a program: a
    packaged build has no interpreter to hand.
    """
    sys.path.insert(0, str(HERE))
    import ps3_pkg_extract
    # These mods are published as a pair: "...-Part_1.pkg", a few hundred
    # bytes, and "...-Part_2.pkg", which is the whole mod. A PS3 installs
    # both, and a person picking one naturally picks the first. So whichever
    # was picked, every part beside it is opened into the same place.
    parts = [Path(pkg)]
    m = re.match(r"(.*)-Part_\d+\.pkg$", Path(pkg).name, re.IGNORECASE)
    if m:
        siblings = sorted(Path(pkg).parent.glob(glob.escape(m.group(1)) + "-Part_*.pkg"))
        if siblings:
            parts = siblings
    for part in parts:
        say(tr("Opening %s", "Abriendo %s") % part.name)
        ps3_pkg_extract.extract(str(part), str(into))
    usrdir = Path(into) / "USRDIR"
    return usrdir if usrdir.is_dir() else Path(into)


def read_about(root):
    """What a built mod says about itself, or nothing if it does not say."""
    out = {}
    note = Path(root) / ABOUT
    if note.is_file():
        for line in note.read_text(encoding="utf-8").splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                out[k.strip()] = v.strip()
    return out


def listed(game):
    """What the game's own mods.list says, keyed by id.

    A mod built by the workshop tool has no mod.txt of its own; its name and
    version live only in this file. Reading both means a game folder built
    either way shows the same thing.
    """
    out = {}
    path = Path(game) / MOD_LIST
    if not path.is_file():
        return out
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.startswith("mod "):
            continue
        field = line[4:].split("	")
        if len(field) < 3:
            continue
        out[field[0].strip()] = {
            "id": field[0].strip(), "path": field[1].strip(),
            "name": field[2].strip(),
            "version": field[3].strip() if len(field) > 3 else "",
            "author": field[4].strip() if len(field) > 4 else "",
            "files": field[5].strip() if len(field) > 5 else "",
        }
    return out


def installed(game):
    """The base game, then every mod, in the order they are listed."""
    game = Path(game)
    known = listed(game)
    out = [{"id": BASE, "name": "Base game", "path": str(game),
            "version": "", "author": "", "files": ""}]
    mods = game / MODS_DIR
    if mods.is_dir():
        for child in sorted(mods.iterdir()):
            if not child.is_dir() or not is_game_folder(child):
                continue
            about = dict(known.get(child.name, {}))
            about.update({k: v for k, v in read_about(child).items() if v})
            about["id"] = child.name
            about["path"] = str(child)
            about.setdefault("name", child.name)
            out.append(about)
    return out


def active_id(game):
    """Which root the game is set to start in, from its own list."""
    listing = Path(game) / MOD_LIST
    if listing.is_file():
        for line in listing.read_text(encoding="utf-8").splitlines():
            if line.startswith("active "):
                return line.split(None, 1)[1].strip()
    return BASE


def write_mod_list(game, mods, active, into):
    lines = ["# Written by the mod manager. LT+Y on the main menu opens the "
             "chooser.",
             "# mod <id> <TAB> <root> <TAB> <name> <TAB> <version> <TAB> "
             "<author> <TAB> <files>",
             "active {}".format(active)]
    for m in mods:
        lines.append("mod {}\t{}\t{}\t{}\t{}\t{}".format(
            m["id"], m["path"], m.get("name", m["id"]), m.get("version", ""),
            m.get("author", ""), m.get("files", "")))
    (Path(into) / MOD_LIST).write_text("\n".join(lines) + "\n",
                                       encoding="utf-8")


# What the port draws its own screens with - the mod list on the main menu
# and the video panel - and what this manager's window is set in: the front
# end's two typefaces and the help bar's button pictures, unpacked from the
# base game into `ui` beside the executable. Only the base game's copies are
# read, since a mod's came from the PS3 and has PlayStation buttons in it.
UI_FILES = ("display.ttf", "text.ttf", "glyph_a.tex", "glyph_b.tex",
            "glyph_x.tex", "glyph_y.tex", "glyph_lt.tex", "glyph_dpad.tex")


def unname_commentary(game, say=lambda _s: None):
    """Every installed mod's commentary, without player names. A mod
    installed by an older manager still has them; this is cheap and does
    nothing to a root it has already been through."""
    for m in installed(game):
        if m["id"] != BASE:
            commentary.strip_root(m["path"], say)


def stage_ui(game, say=lambda _s: None):
    """Unpack the game's typefaces and button pictures, if any are missing."""
    game = Path(game)
    if not is_game_folder(game):
        return
    if all((game / "ui" / f).is_file() for f in UI_FILES):
        return
    try:
        import dlc
        dlc.stage_fonts(game)
        dlc.stage_glyphs(game)
    except Exception as exc:                     # noqa: BLE001
        # Nothing depends on these: without them the game draws its own
        # screens in the runtime's face, and this window in the system's.
        say(tr("  could not unpack the game's typefaces: %s", "  no se pudieron extraer las letras del juego: %s") % exc)


def brand_server(root):
    """The game's notices name EA's servers, which are gone: name ours instead.

    Rewritten in place, never longer than the original text. Safe to repeat.
    """
    path = Path(root) / "data" / "xenon" / "loc" / "eng_us.db"
    if not path.is_file():
        return 0
    import locdb
    db = locdb.LocDb(str(path))
    theirs = re.compile(r"EA (?:Sports )?[Ss]ervers?")
    changed = 0
    for token, text in list(db.strings.items()):
        if not theirs.search(text):
            continue
        new = theirs.sub("OpenJam Server", text).replace("Server are", "Server is")
        short = new.replace(" at this time", "").replace(" at the current moment", "")
        for candidate in (new, short, short.split(". ")[0].rstrip(".") + ".",
                          theirs.sub("OpenJam", text), "OpenJam Server unavailable."):
            try:
                db.rewrite(token, candidate)
            except (ValueError, KeyError):
                continue
            changed += 1
            break
    if changed:
        db.save(str(path))
    return changed


def restore_online(game, root):
    """Mods made for PS3 blank "Online Arena" and warn against going online.

    Online works here, so those few strings get the base game's text back.
    """
    mine = Path(root) / "data" / "xenon" / "loc" / "eng_us.db"
    base = Path(game) / "data" / "xenon" / "loc" / "eng_us.db"
    if Path(root).resolve() == Path(game).resolve() or not (mine.is_file() and base.is_file()):
        return 0
    import locdb
    db, stock = locdb.LocDb(str(mine)), locdb.LocDb(str(base)).strings
    changed = 0
    for token, text in list(db.strings.items()):
        blanked = token == "TXT_ONLINE_ARENA" and not text.strip(" -")
        if not blanked and "does not support online" not in text:
            continue
        new = ("You need to be signed in to play online." if token == "OSDK_SIGNIN_REQUIRED"
               else stock.get(token))
        if not new:
            continue
        try:
            db.set(token, new, expendable=frontend.expendable)
        except (ValueError, KeyError):
            continue
        changed += 1
    if changed:
        db.save(str(mine))
    return changed


def prepare_base_game(game, say=lambda _s: None, *, refresh_art=True):
    """Stage the PC menu and optional art, even with no mods installed."""
    if not is_game_folder(game):
        return
    try:
        ready = frontend.is_ready(game)
        if refresh_art or not ready:
            stage_ui(game, say)
        if not ready:
            mods = [m for m in installed(game) if m["id"] != BASE]
            frontend.apply(game, mods)
        brand_server(game)
    except (SystemExit, Exception) as exc:
        say(tr("  could not prepare the PC main menu: %s", "  no se pudo preparar el menú de PC: %s") % exc)


def refresh_lists(game):
    """Tell every root about every other one."""
    game = Path(game)
    mods = installed(game)
    active = active_id(game)
    if active not in {m["id"] for m in mods}:
        active = BASE
    for m in mods:
        write_mod_list(game, mods, active, m["path"])
    return mods


def refresh_menus(game, say=lambda _s: None):
    """Redraw every root's mod list, because the list itself changed."""
    game = Path(game)
    mods = installed(game)
    listed = [m for m in mods if m["id"] != BASE]
    for m in mods:
        try:
            frontend.apply(m["path"], listed,
                           None if m["id"] == BASE else m["id"])
            brand_server(m["path"])
            restore_online(game, m["path"])
        except SystemExit as exc:            # not a game root; leave it
            say(tr("  skipped %s (%s)", "  se omitió %s (%s)") % (m["id"], exc))
        except Exception as exc:
            say(tr("  could not redraw %s: %s", "  no se pudo actualizar %s: %s") % (m["id"], exc))


def _stage_ps3_alias(root):
    """Expose Xenon assets at the PS3 path used by mod data."""
    alias, xenon = root / "data" / "ps3", root / "data" / "xenon"
    if not xenon.is_dir() or alias.exists() or alias.is_symlink():
        return
    if os.name == "nt":
        try:
            # Keep the native Windows junction where available.
            subprocess.run(["cmd", "/c", "mklink", "/J", str(alias),
                            str(xenon)], check=True, capture_output=True,
                           creationflags=NO_WINDOW)
            return
        except (OSError, subprocess.CalledProcessError):
            pass

    # ReXGlue's Linux guest VFS indexes physical directories but does not
    # recurse into directory symlinks. A normal guest open can miss a file
    # under such a link even though it exists on the host.
    alias.mkdir()
    for path, rel in rel_files(xenon):
        target = alias / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        link_or_copy(path, target)


def short_name(text):
    """The name a player picks from, out of a package's file name or an older
    long name: no part number, no version or author, no "NBA JAM" in front.
    "NBA_JAM_1990s_On_Fire_Edition_v1.1_by_johnz1-Part_2.pkg" becomes
    "1990s On Fire Edition"."""
    name = re.sub(r"\.pkg$", "", str(text).strip(), flags=re.IGNORECASE)
    name = re.sub(r"[_\-\s]+part[_\-\s]*\d+$", "", name, flags=re.IGNORECASE)
    name = " ".join(name.replace("_", " ").replace("-", " ").split())
    name = re.sub(r"\s+v\d[\d.]*(\s+by\s+.*)?$", "", name,
                  flags=re.IGNORECASE) or name
    bare = re.sub(r"^NBA JAM\b[\s:]*", "", name, flags=re.IGNORECASE)
    # "NBA JAM On Fire Edition" alone is the game's own name; leave it whole.
    if bare and not bare.lower().startswith("on fire"):
        name = bare
    return name or "Mod"


def same_mod(game, name):
    """The id of the installed mod that goes by this short name, or None.
    Part_1 and Part_2 of a package give the same name, and so does a mod an
    older manager installed under the long one."""
    want = short_name(name)
    for m in installed(game):
        if m["id"] != BASE and (
                m["id"] == slugify(want) or
                short_name(m.get("name", m["id"])).lower() == want.lower()):
            return m["id"]
    return None


def install(game, source, name=None, version="", author="", say=print,
            progress=lambda _done, _total: None):
    """Put a mod into the game folder. `source` is a .pkg or a folder."""
    game = Path(game)
    if not is_game_folder(game):
        raise RuntimeError(tr("%s is not the game folder", "%s no es la carpeta del juego") % game)
    source = Path(source)

    # Taken before a package is opened: `source` becomes a temporary folder.
    name = short_name(name or source.name)
    temp = None
    try:
        if source.is_file() and source.suffix.lower() == ".pkg":
            temp = Path(tempfile.mkdtemp(prefix="nbajam_pkg_"))
            source = unpack_here(source, temp, say)
        data = source / "data" if (source / "data").is_dir() else source
        if not (data / "ps3").is_dir() and not (data / "xenon").is_dir():
            raise RuntimeError(tr("no game data inside that - expected a PS3 mod", "no hay datos del juego ahí: se esperaba un mod de PS3"))

        # A mod already here under this name is replaced, not doubled, and
        # keeps its id so it keeps its saves.
        mod_id = same_mod(game, name) or slugify(name)
        root = game / MODS_DIR / mod_id
        if root.exists():
            shutil.rmtree(root)
        root.mkdir(parents=True)

        # What the mod brings, mapped onto this build's names.
        mod_files = {}
        for path, rel in rel_files(data):
            mapped = map_path(rel)
            if mapped.endswith(SKIP_SUFFIXES) or any(
                    p.match(mapped) for p in SKIP_PATTERNS):
                continue
            mod_files["data/" + mapped] = path

        base = list(base_game_files(game))
        total = len(base) + len(mod_files)
        say(tr("Building %s from %d game files and %d mod files", "Creando %s con %d archivos del juego y %d del mod")
            % (mod_id, len(base), len(mod_files)))

        done = 0
        replaced = added = converted = 0
        for path, rel in base:
            target = root / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            if rel in mod_files:
                src = mod_files.pop(rel)
                if rel.lower().endswith(".ast") and _convert(src, target, path):
                    converted += 1
                else:
                    shutil.copy2(src, target)
                replaced += 1
            else:
                link_or_copy(path, target)
            done += 1
            progress(done, total)
        for rel, src in mod_files.items():           # files the game lacks
            target = root / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, target)
            added += 1
            done += 1
            progress(done, total)

        say(tr("  %d files replaced, %d added, %d archives converted", "  %d archivos reemplazados, %d añadidos, %d convertidos")
            % (replaced, added, converted))

        # EA's last roster update, which every published mod carries because
        # every published mod's rosters name the players in it. It sits
        # beside the mod's data rather than inside it, so the loop above did
        # not see it. Converted and kept beside the game's data, which is
        # where the game looks for it. See tools/roster_update.py.
        update = source / roster_update.NAME
        if update.is_file():
            try:
                n = roster_update.install(str(update), str(root), quiet=True)
                say(tr("  the roster update came too: %d texture(s) converted", "  también venia la actualización de plantillas: %d textura(s)") % n)
            except Exception as exc:                 # noqa: BLE001
                say(tr("  the bundled roster update would not convert: %s", "  no se pudo convertir la actualización de plantillas: %s") % exc)

        # The announcer keeps the base game's voice but must not name the
        # base game's players. See tools/commentary.py.
        commentary.strip_root(root, say)
        # A hard-linked alias must follow the atomic commentary XML rewrite.
        _stage_ps3_alias(root)

        (root / ABOUT).write_text(
            "id = {}\nname = {}\nversion = {}\nauthor = {}\nfiles = {}\n"
            .format(mod_id, name, version, author, replaced + added),
            encoding="utf-8")

        # Saves live with the game, one folder per mod, so removing a mod
        # cannot take anyone's progress with it.
        (game / SAVE_DIR / mod_id).mkdir(parents=True, exist_ok=True)
        (root / SAVE_MARKER).write_text(
            "../../{}/{}\n".format(SAVE_DIR, mod_id), encoding="utf-8")

        say(tr("Redrawing the menus", "Actualizando los menús"))
        refresh_menus(game, say)
        refresh_lists(game)
        say(tr("Installed %s", "%s instalado") % name)
        return mod_id
    finally:
        if temp and temp.exists():
            shutil.rmtree(temp, ignore_errors=True)


def _convert(src, target, stock):
    """Convert one archive's artwork, keeping the disc's own answers."""
    try:
        return ast_repack.repack(str(src), str(target), stock=stock, quiet=True)
    except Exception:
        if Path(target).exists():
            Path(target).unlink()
        return False


def remove(game, mod_id, keep_saves=True, say=print):
    """Take a mod out again. Its saves stay unless asked otherwise."""
    game = Path(game)
    root = game / MODS_DIR / mod_id
    if not root.is_dir():
        raise RuntimeError(tr("no mod called %s", "no existe el mod %s") % mod_id)
    shutil.rmtree(root)
    if not keep_saves:
        shutil.rmtree(game / SAVE_DIR / mod_id, ignore_errors=True)
    say(tr("Removed %s", "%s quitado") % mod_id)
    refresh_menus(game, say)
    refresh_lists(game)


def set_active(game, mod_id):
    """Which root the game starts in next time."""
    game = Path(game)
    mods = installed(game)
    if mod_id not in {m["id"] for m in mods}:
        raise RuntimeError(tr("no mod called %s", "no existe el mod %s") % mod_id)
    for m in mods:
        write_mod_list(game, mods, mod_id, m["path"])


def unlock_legends(game):
    """Legends locks both Road Trip teams; free the user's side (Team index 0)."""
    for path in Path(game).glob("mods/*legends*/data/common/gamemode/rc_*.xml"):
        try:
            data = path.read_bytes()
            lines = data.splitlines(True)
            for i, line in enumerate(lines):
                if b'<Team index="0"' in line:
                    for key in (b"teameditable", b"playereditable"):
                        line = line.replace(key + b'="false"', key + b'="true"')
                    lines[i] = line
            fixed = b"".join(lines)
            if fixed != data:
                # A new file, so a hard link shared with another copy survives.
                temp = path.with_suffix(".tmp")
                temp.write_bytes(fixed)
                os.replace(temp, path)
        except OSError as exc:
            print("Legends unlock skipped:", exc)


def play(game):
    """Start whichever root is active."""
    game = Path(game)
    unlock_legends(game)
    mods = {m["id"]: m for m in installed(game)}
    root = mods.get(active_id(game), mods[BASE])["path"]
    try:
        brand_server(root)
        restore_online(game, root)
    except Exception:                                # noqa: BLE001
        pass
    ini = game / "openjam_online.ini"
    if ini.is_file() and Path(root).resolve() != game.resolve():
        shutil.copy2(ini, Path(root) / ini.name)
    exe = game / GAME_EXE
    subprocess.Popen([str(exe), '--game_data_root=%s' % root], cwd=root,
                     env=game_env(game), creationflags=NO_WINDOW)
