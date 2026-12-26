"""The ONLINE banner and set-up window for NBA JAM Mod Manager.

In modmanager.py:

    import online_panel                              # with the other imports
    online_panel.add_online_panel(self, self.game)   # in Manager.__init__, after self._build()

Standard library only. The game key is never shown on screen or logged.
"""
import os
import sys
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox
from uilang import tr

INI_NAME = "openjam_online.ini"
DEFAULT_SERVER = "23.94.131.169"
DEFAULT_PORT = "36000"

INK, PLATE, ROW = "#070c15", "#0b1220", "#101c30"
TEXT, QUIET, ORANGE = "#f2f5f8", "#93a5bd", "#ffa23c"
HOT, GOLD, GREEN = "#ff5a00", "#ffd000", "#1f9d55"
FACE = "Segoe UI"


def read_ini(path):
    values = {}
    try:
        lines = Path(path).read_text(encoding="utf-8-sig", errors="replace").splitlines()
    except OSError:
        return values
    for line in lines:
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            key, value = line.split("=", 1)
            values[key.strip().lower()] = value.strip()
    return values


def is_set_up(values):
    return all(values.get(k) for k in ("server", "port", "usuario", "clave"))


def target_folders(game):
    """The game folder and every installed mod: each one reads its own ini."""
    game = Path(game)
    mods = game / "mods"
    found = [p for p in mods.iterdir() if (p / "mod.txt").is_file()] if mods.is_dir() else []
    return [game] + sorted(found)


def set_address(text, server, port):
    """The ini text with server= and port= replaced, everything else kept."""
    wanted = {"server": server, "port": port}
    out = []
    for line in text.splitlines():
        key = line.split("=", 1)[0].strip().lower()
        if "=" in line and key in wanted:
            line = "%s=%s" % (key, wanted.pop(key))
        out.append(line)
    out += ["%s=%s" % item for item in wanted.items()]
    return "\n".join(out) + "\n"


def write_all(game, text):
    for folder in target_folders(game):
        temp = folder / (INI_NAME + ".tmp")
        temp.write_text(text, encoding="utf-8")
        os.replace(temp, folder / INI_NAME)


class OnlineDialog(tk.Toplevel):
    def __init__(self, parent, game, on_change):
        super().__init__(parent)
        self.game, self.on_change = Path(game), on_change
        values = read_ini(self.game / INI_NAME)
        self.server = tk.StringVar(value=values.get("server") or DEFAULT_SERVER)
        self.port = tk.StringVar(value=values.get("port") or DEFAULT_PORT)

        self.title(tr("Play Online", "Jugar en línea"))
        self.configure(bg=INK, padx=24, pady=18)
        self.resizable(False, False)
        self.transient(parent)

        tk.Label(self, text=tr("PLAY ONLINE IN 3 STEPS", "JUEGA EN LÍNEA EN 3 PASOS"), bg=INK, fg=GOLD,
                 font=(FACE, 20, "bold")).pack(anchor="w", pady=(0, 10))

        box = self._step("1", tr("Server address", "Dirección del servidor"))
        row = tk.Frame(box, bg=ROW)
        row.pack(anchor="w", pady=(4, 0))
        self._entry(row, self.server, 24)
        tk.Label(row, text=tr("  port ", "  puerto "), bg=ROW, fg=QUIET, font=(FACE, 10)).pack(side="left")
        self._entry(row, self.port, 7)

        box = self._step("2", tr("Create your free account on the web page,\nsign in and download your ",
                                 "Crea tu cuenta gratis en la página web,\ninicia sesión y descarga tu ") + INI_NAME)
        self._button(box, tr("REGISTER  \u279c", "REGISTRARSE  \u279c"), self.register, HOT, "white")

        box = self._step("3", tr("Load the file you downloaded", "Carga el archivo que descargaste"))
        self._button(box, tr("Choose my ", "Elegir mi ") + INI_NAME, self.load, GOLD, INK)

        self.state_label = tk.Label(self, bg=INK, font=(FACE, 11, "bold"))
        self.state_label.pack(anchor="w", pady=(12, 0))
        self._button(self, tr("Save server address", "Guardar la dirección del servidor"), self.save_address, ROW, TEXT)
        tk.Label(self, text=tr("Never share your ", "No compartas tu ") + INI_NAME + tr(": it holds your game key.", ": contiene tu clave de juego."),
                 bg=INK, fg=QUIET, font=(FACE, 9)).pack(anchor="w", pady=(8, 0))
        self._show_state()

    def _step(self, number, label):
        frame = tk.Frame(self, bg=ROW, padx=12, pady=10)
        frame.pack(fill="x", pady=4)
        tk.Label(frame, text=number, bg=ORANGE, fg=INK, width=3,
                 font=(FACE, 16, "bold")).pack(side="left", anchor="n", padx=(0, 12))
        box = tk.Frame(frame, bg=ROW)
        box.pack(side="left", fill="x", expand=True)
        tk.Label(box, text=label, bg=ROW, fg=TEXT, justify="left",
                 font=(FACE, 11)).pack(anchor="w")
        return box

    def _entry(self, parent, variable, width):
        tk.Entry(parent, textvariable=variable, width=width, bg=PLATE, fg=TEXT,
                 insertbackground=TEXT, relief="flat",
                 font=("Consolas", 12)).pack(side="left", ipady=4)

    def _button(self, parent, text, command, bg, fg):
        tk.Button(parent, text=text, command=command, bg=bg, fg=fg, relief="flat",
                  activebackground=ORANGE, activeforeground=INK, cursor="hand2",
                  font=(FACE, 12, "bold"), padx=18, pady=6).pack(anchor="w", pady=(8, 0))

    def _address(self):
        server, port = self.server.get().strip(), self.port.get().strip()
        ok = server and all(c.isalnum() or c in ".-" for c in server)
        if not ok or not port.isdigit() or not 0 < int(port) < 65536:
            messagebox.showerror(tr("Play Online", "Jugar en línea"), tr("Check the server address and port.", "Revisa la dirección y el puerto del servidor."), parent=self)
            return None
        return server, port

    def _show_state(self):
        values = read_ini(self.game / INI_NAME)
        if is_set_up(values):
            self.state_label.configure(fg="#4ade80",
                                       text=tr("\u2714 Set up for: ", "\u2714 Configurado para: ") + values["usuario"])
        else:
            self.state_label.configure(fg=ORANGE, text=tr("Not set up yet", "Aún sin configurar"))

    def register(self):
        address = self._address()
        if address:
            url = "https://%s/web" % address[0]
            if hasattr(os, "startfile"):
                os.startfile(url)        # Windows: the default browser
            else:
                import webbrowser
                webbrowser.open(url)

    def load(self):
        downloads = Path.home() / "Downloads"
        chosen = filedialog.askopenfilename(
            parent=self, title=tr("Choose your ", "Elige tu ") + INI_NAME,
            initialdir=str(downloads if downloads.is_dir() else Path.home()),
            filetypes=[(tr("Online file", "Archivo online"), "*.ini")])
        if not chosen:
            return
        values = read_ini(chosen)
        if not is_set_up(values):
            messagebox.showerror(tr("Play Online", "Jugar en línea"), tr("That is not a complete online file.\nDownload it again from your account page.",
                                    "Ese archivo está incompleto.\nDescárgalo otra vez desde tu cuenta."), parent=self)
            return
        try:
            write_all(self.game, Path(chosen).read_text(encoding="utf-8-sig"))
        except (OSError, UnicodeError) as error:
            messagebox.showerror(tr("Play Online", "Jugar en línea"), tr("Could not save: %s", "No se pudo guardar: %s") % error, parent=self)
            return
        self.server.set(values["server"])
        self.port.set(values["port"])
        self._show_state()
        self.on_change()

    def save_address(self):
        address = self._address()
        if not address:
            return
        ini = self.game / INI_NAME
        try:
            text = ini.read_text(encoding="utf-8-sig") if ini.is_file() else ""
            write_all(self.game, set_address(text, *address))
        except (OSError, UnicodeError) as error:
            messagebox.showerror(tr("Play Online", "Jugar en línea"), tr("Could not save: %s", "No se pudo guardar: %s") % error, parent=self)
            return
        self._show_state()
        self.on_change()


class OnlineBanner(tk.Frame):
    """Flashes until the player is set up, then turns solid green."""

    def __init__(self, parent, game):
        super().__init__(parent, padx=18, pady=10, cursor="hand2")
        self.game, self.lit = Path(game), False
        words = tk.Frame(self)
        words.pack(side="left")
        self.big = tk.Label(words, font=(FACE, 24, "bold"), anchor="w")
        self.big.pack(anchor="w")
        self.small = tk.Label(words, font=(FACE, 11, "bold"), anchor="w")
        self.small.pack(anchor="w")
        self.button = tk.Button(self, relief="flat", bg=INK, fg=GOLD, cursor="hand2",
                                activebackground=ROW, activeforeground=GOLD,
                                font=(FACE, 15, "bold"), padx=20, pady=10,
                                command=self.open)
        self.button.pack(side="right")
        self.painted = [self, words, self.big, self.small]
        for widget in self.painted:
            widget.bind("<Button-1>", lambda _e: self.open())
        self.refresh()
        self._flash()

    def refresh(self):
        values = read_ini(self.game / INI_NAME)
        self.ready = is_set_up(values)
        if self.ready:
            self.big.configure(text=tr("\u2714 ONLINE SET UP", "\u2714 ONLINE LISTO"))
            self.small.configure(text=tr("Player: %s   \u2022   Server: %s", "Jugador: %s   \u2022   Servidor: %s")
                                 % (values["usuario"], values["server"]))
            self.button.configure(text=tr("SETTINGS", "AJUSTES"))
            self._paint(GREEN, "white")
        else:
            self.big.configure(text=tr("\u2605 PLAY ONLINE! \u2605", "\u2605 ¡JUEGA ONLINE! \u2605"))
            self.small.configure(text=tr("Matches, friends, rooms  \u2022  FREE account", "Partidas, amigos, salas  \u2022  cuenta GRATIS"))
            self.button.configure(text=tr("REGISTER NOW  \u279c", "REGÍSTRATE  \u279c"))
            self._paint(HOT, "white")

    def _paint(self, bg, fg):
        for widget in self.painted:
            widget.configure(bg=bg)
        self.big.configure(fg=fg)
        self.small.configure(fg=fg)

    def _flash(self):
        if not self.ready:
            self.lit = not self.lit
            self._paint(GOLD, INK) if self.lit else self._paint(HOT, "white")
        self.after(600, self._flash)

    def open(self):
        OnlineDialog(self.winfo_toplevel(), self.game, self.refresh)


def add_online_panel(window, game):
    banner = OnlineBanner(window, game)
    others = [w for w in window.pack_slaves() if w is not banner]
    where = {"before": others[0]} if others else {}
    banner.pack(fill="x", padx=22, pady=(14, 0), **where)
    window.geometry("760x680")
    window.minsize(680, 600)
    return banner


if __name__ == "__main__":
    # Preview on its own:  python online_panel.py <game folder>
    root = tk.Tk()
    root.title("NBA JAM: On Fire Edition - Mod Manager")
    root.configure(bg=INK)
    tk.Label(root, text="MODS", bg=INK, fg=ORANGE,
             font=(FACE, 22, "bold")).pack(anchor="w", padx=22, pady=(10, 0))
    add_online_panel(root, sys.argv[1] if len(sys.argv) > 1 else ".")
    root.mainloop()
