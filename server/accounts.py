"""Accounts (username and password), friends and invitations. Only with --accounts.

The web page is at http://server:36000/web. The game sends username and password (openjam_online.ini)
when it registers (POST /players); from then on that IP may use the server.

Data is stored in accounts.db (SQLite, ships with Python). If there is an older accounts.json, it is
imported the first time only.

Warning: without HTTPS the password travels unencrypted. Do not use a password you use elsewhere.
"""

import functools
import hashlib
import hmac
import html
import itertools
import json
import os
import re
import secrets
import threading
import time
from pathlib import Path
from urllib.parse import parse_qs

import i18n

HERE = Path(__file__).parent
DATA_FILE = HERE / "accounts.db"
OLD_FILE = HERE / "accounts.json"     # previous format
INVITE_FILE = HERE / "invite.txt"   # code needed to create an account
MAIL_FILE = HERE / "mail.json"    # account that sends the codes; if present, they replace the invite code
CODE_MINUTES = 15
HTTPS_FILE = HERE / "https.txt"   # if present (https://address), the web is only served encrypted
NAME_RE = re.compile(r"^[A-Za-z][A-Za-z0-9_]{2,14}$")   # like a GamerTag: 3 to 15
AUTH_HOURS = 24          # how long an IP stays authorised after the game signs in
INVITE_MINUTES = 30      # how long "play with" lasts
ITERATIONS = 200_000     # only for passwords stored before scrypt
SCRYPT = dict(n=2 ** 15, r=8, p=3, maxmem=64 * 1024 * 1024, dklen=32)   # OWASP, 32 MiB
EMAIL_RE = re.compile(r"^[^@\s<>'\"]{1,64}@[A-Za-z0-9.-]{1,185}\.[A-Za-z]{2,24}$")
BACKUP_KEEP = 7          # daily copies of accounts.db to keep

active = False
lock = threading.RLock()
db = None
db_lock = threading.Lock()   # separate from lock: the relay asks per packet and must not wait for pbkdf2
web_sessions = {}        # cookie -> (lowercase username, form token, when)
attempts = {}            # ip -> [times] of sign-in or sign-up attempts
pairs = {}               # username -> (partner, expires)
on_paired = None         # function that matches both if they were already searching
rivals = lambda key: []  # names of the other players in the current match; set by the server
invites = {}             # invited user -> {from: expires}
lobby_modes = {}         # who -> mode of their lobby: "0" Road Trip, "1" Online Arena
arena = {}               # (guest, from) -> Arena room data; the invitation itself is in invites
joins = {}               # username -> (data to enter the other's room, expires); picked up by their game
invite_n = {}            # (guest, from) -> invitation number: if it changes, the game notifies again
accepted = {}            # (host, guest) -> until when the host is told the guest accepted
next_invite = itertools.count(1)
ACCEPTED_SECONDS = 20
ARENA_INVITE_SECONDS = 300
JOIN_SECONDS = 60
ARENA_RE = re.compile(r"arena:([0-9A-Fa-f]{120})")   # XSESSION_INFO (60 bytes) en hexadecimal
online = lambda: set()   # names (lowercase) connected now; set by the server
tokens = {}              # game session for friends -> (lowercase username, when)
presence = {}            # username -> last time their game asked for their friends
PRESENCE_SECONDS = 15
editions = {}            # username -> base game or mod currently open
inbox = {}               # username -> private messages to deliver: (from, text)
direct_last = {}         # username -> time of their last private message
status_of = lambda key: ""   # "partida" (in a match) / "buscando" (searching) / "" (set by the server, like rivals)
ROOM_MAX = 8             # players per room
ROOM_INVITE_SECONDS = 300
ROOM_IDLE_SECONDS = 90   # no list request (game closed): leaves the room
CHAT_MAX = 120           # characters per message
CHAT_KEEP = 50           # messages kept per room
CHAT_PER_REPLY = 20
CHAT_GAP = 1.5           # seconds between messages from one account
rooms = {}               # id -> room (in memory: lost when the server restarts)
room_of = {}             # username -> id of their room
chat_last = {}           # username -> time of their last message
_room_ids = [0]


SCHEMA = """
CREATE TABLE IF NOT EXISTS accounts (
    key TEXT PRIMARY KEY, name TEXT NOT NULL, salt TEXT NOT NULL, hash TEXT NOT NULL,
    xuid TEXT NOT NULL DEFAULT '', ip TEXT NOT NULL DEFAULT '', seen REAL NOT NULL DEFAULT 0,
    email TEXT NOT NULL DEFAULT '', gamekey TEXT NOT NULL DEFAULT '',
    webip TEXT NOT NULL DEFAULT '', webseen REAL NOT NULL DEFAULT 0, admin INTEGER NOT NULL DEFAULT 0);
CREATE INDEX IF NOT EXISTS accounts_ip ON accounts (ip);
CREATE INDEX IF NOT EXISTS accounts_xuid ON accounts (xuid);
CREATE TABLE IF NOT EXISTS friends (a TEXT NOT NULL, b TEXT NOT NULL, PRIMARY KEY (a, b));
CREATE TABLE IF NOT EXISTS requests (target TEXT NOT NULL, sender TEXT NOT NULL, PRIMARY KEY (target, sender));
CREATE TABLE IF NOT EXISTS recent (key TEXT NOT NULL, other TEXT NOT NULL, at REAL NOT NULL, PRIMARY KEY (key, other));
CREATE TABLE IF NOT EXISTS blocks (owner TEXT NOT NULL, other TEXT NOT NULL, at REAL NOT NULL, PRIMARY KEY (owner, other));
"""


def start(log):
    global active, db
    import sqlite3   # here: the home server (no accounts) does not need it
    active = True
    db = sqlite3.connect(DATA_FILE, check_same_thread=False)
    db.row_factory = sqlite3.Row
    db.executescript(SCHEMA)
    if "email" not in [c["name"] for c in db.execute("PRAGMA table_info(accounts)")]:
        db.execute("ALTER TABLE accounts ADD COLUMN email TEXT NOT NULL DEFAULT ''")
    if "gamekey" not in [c["name"] for c in db.execute("PRAGMA table_info(accounts)")]:
        db.execute("ALTER TABLE accounts ADD COLUMN gamekey TEXT NOT NULL DEFAULT ''")
    # webip is separate from ip: ip authorizes the use of the game server and the web must not touch it
    for column, kind in (("webip", "TEXT NOT NULL DEFAULT ''"), ("webseen", "REAL NOT NULL DEFAULT 0"),
                         ("admin", "INTEGER NOT NULL DEFAULT 0")):
        if column not in [c["name"] for c in db.execute("PRAGMA table_info(accounts)")]:
            db.execute(f"ALTER TABLE accounts ADD COLUMN {column} {kind}")
    db.execute("CREATE UNIQUE INDEX IF NOT EXISTS accounts_email ON accounts (email) WHERE email != ''")
    db.commit()
    if OLD_FILE.exists():
        import_old(log)
    if not INVITE_FILE.exists():
        INVITE_FILE.write_text(secrets.token_hex(4) + "\n", encoding="utf-8")
    count = query("SELECT COUNT(*) FROM accounts")[0][0]
    log(f"ACCOUNTS: {count} registered. Sign-up code: in {INVITE_FILE.name}")
    threading.Thread(target=backup_loop, args=(db, log), daemon=True).start()


def backup(source):
    """Consistent copy of the database (even while in use) in backups/, one per day."""
    import sqlite3
    folder = DATA_FILE.parent / "backups"
    folder.mkdir(mode=0o700, exist_ok=True)
    target = folder / f"accounts-{time.strftime('%Y%m%d')}.db"
    copy = sqlite3.connect(target)
    try:
        with db_lock:
            source.backup(copy)
    finally:
        copy.close()
    os.chmod(target, 0o600)
    for old in sorted(folder.glob("accounts-*.db"))[:-BACKUP_KEEP]:
        old.unlink()


def backup_loop(source, log):
    while source is db:
        try:
            backup(source)
        except Exception as error:   # a failed copy must not bring the server down
            log(f"ACCOUNTS: backup failed: {error}")
        time.sleep(24 * 3600)


def import_old(log):
    old = json.loads(OLD_FILE.read_text(encoding="utf-8"))
    statements = []
    for key, a in old.items():
        statements.append(("INSERT OR IGNORE INTO accounts (key, name, salt, hash, xuid, ip, seen) VALUES (?,?,?,?,?,?,?)",
                           (key, a["name"], a["salt"], a["hash"], a["xuid"], a["ip"], a["seen"])))
        statements += [("INSERT OR IGNORE INTO friends VALUES (?,?)", (key, k)) for k in a["friends"]]
        statements += [("INSERT OR IGNORE INTO requests VALUES (?,?)", (key, k)) for k in a["requests"]]
    write(*statements)
    os.replace(OLD_FILE, OLD_FILE.with_suffix(".json.importado"))
    log(f"ACCOUNTS: {len(old)} imported from {OLD_FILE.name}")


def query(sql, args=()):
    with db_lock:
        return db.execute(sql, args).fetchall()


def write(*statements):
    """Several statements (sql, args) in a single transaction."""
    with db_lock, db:
        for sql, args in statements:
            db.execute(sql, args)


def get(key):
    rows = query("SELECT * FROM accounts WHERE key = ?", (key,))
    return rows[0] if rows else None


def friends_of(key):
    return [r[0] for r in query("SELECT b FROM friends WHERE a = ? ORDER BY rowid", (key,))]


def requests_for(key):
    return [r[0] for r in query("SELECT sender FROM requests WHERE target = ? ORDER BY rowid", (key,))]


def hash_password(password, salt):
    return "scrypt$" + hashlib.scrypt(password.encode(), salt=bytes.fromhex(salt), **SCRYPT).hex()


def check_password(name, password):
    account = get(str(name).lower())
    salt = account["salt"] if account else "00" * 16   # same work whether or not the user exists
    password = str(password)
    old = bool(account) and not account["hash"].startswith("scrypt$")
    if old:
        digest = hashlib.pbkdf2_hmac("sha256", password.encode(), bytes.fromhex(salt), ITERATIONS).hex()
    else:
        digest = hash_password(password, salt)
    if not account or not hmac.compare_digest(digest, account["hash"]):
        return None
    if old:   # the right password lets us store it again with the new scheme
        write(("UPDATE accounts SET hash = ? WHERE key = ?", (hash_password(password, salt), account["key"])))
        account = get(account["key"])
    return account


def check_game(name, secret):
    """What the game sends: the game key from the downloaded ini, or the password."""
    account = get(str(name).lower())
    if account and account["gamekey"]:
        if hmac.compare_digest(hashlib.sha256(str(secret).encode()).hexdigest(), account["gamekey"]):
            return account
    return check_password(name, secret)


def game_file(key, server):
    """Creates a new game key (the previous one stops working) and returns openjam_online.ini."""
    secret = secrets.token_urlsafe(24)
    write(("UPDATE accounts SET gamekey = ? WHERE key = ?", (hashlib.sha256(secret.encode()).hexdigest(), key)))
    return "\r\n".join([
        "# SERVER OPENJAM. Put this file in the game folder, next to the game program.",
        "# clave is a game key made for this file, not your password. Do not share this file.",
        f"server={server}", "port=36000", f"usuario={get(key)['name']}", f"clave={secret}", ""])


def email_taken(email, key=""):
    return bool(query("SELECT 1 FROM accounts WHERE email = ? AND key != ?", (email, key)))


def create(name, password, email=""):
    """Returns None if created, or the reason why not. The web always sends the email."""
    email = email.strip().lower()
    with lock:
        problem = check_new(name, password, email)
        if problem:
            return problem
        salt = secrets.token_hex(16)
        write(("INSERT INTO accounts (key, name, salt, hash, email) VALUES (?,?,?,?,?)",
               (name.lower(), name, salt, hash_password(password, salt), email)))
    return None


def check_new(name, password, email):
    if not NAME_RE.match(name):
        return "Username: 3 to 15 letters, numbers or _, starting with a letter."
    if not 8 <= len(password) <= 64:
        return "Password: 8 to 64 characters."
    if email and not EMAIL_RE.match(email):
        return "That email address is not valid."
    if get(name.lower()) or (email and email_taken(email)):
        return "That username or email is not available."
    return None


# ---------------------------------------------------------------- Correo

pending = {}   # email -> sign-up waiting for its code (in memory: lost on restart)


def mail_config():
    try:
        return json.loads(MAIL_FILE.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None


def send_mail(config, to, subject, text):
    import smtplib
    import ssl
    from email.message import EmailMessage
    message = EmailMessage()
    message["From"] = f"SERVER OPENJAM <{config['user']}>"
    message["To"] = to
    message["Subject"] = subject
    message.set_content(text)
    with smtplib.SMTP(config["host"], config["port"], timeout=20) as server:
        server.starttls(context=ssl.create_default_context())
        server.login(config["user"], config["password"])
        server.send_message(message)


def send_later(config, to, subject, text):
    """In another thread: sending is slow and must not stall the rest of the server."""
    def work():
        try:
            send_mail(config, to, subject, text)
        except Exception as error:
            print(f"ACCOUNTS: could not send the email: {type(error).__name__}", flush=True)
    threading.Thread(target=work, daemon=True).start()


def start_signup(config, name, password, email, spanish=False):
    """Stores the sign-up and sends the code. Returns None, or the reason why not."""
    email = email.strip().lower()
    problem = check_new(name, password, email)
    if problem:
        return problem
    now = time.time()
    for old in [e for e, p in pending.items() if p["until"] < now]:
        del pending[old]
    if len(pending) >= 500 or too_many("mail " + email, limit=3, seconds=3600) or too_many("mail all", 80, 86400):
        return "Too many codes sent. Try again later."
    code = f"{secrets.randbelow(10 ** 6):06d}"
    salt = secrets.token_hex(16)
    pending[email] = dict(name=name, salt=salt, hash=hash_password(password, salt), code=code,
                          tries=0, until=now + CODE_MINUTES * 60)
    send_later(config, email, *i18n.code_mail(code, CODE_MINUTES, spanish))
    return None


def finish_signup(email, code):
    """Returns (name, None) if the account was created, or (None, reason)."""
    email = email.strip().lower()
    waiting = pending.get(email)
    if not waiting or waiting["until"] < time.time():
        return None, "That code expired. Create the account again."
    waiting["tries"] += 1
    if not hmac.compare_digest(code.strip().encode(), waiting["code"].encode()):
        if waiting["tries"] >= 5:
            del pending[email]
            return None, "Too many wrong codes. Create the account again."
        return None, "Wrong code."
    del pending[email]
    name = waiting["name"]
    if get(name.lower()) or email_taken(email):
        return None, "That username or email is not available."
    write(("INSERT INTO accounts (key, name, salt, hash, email) VALUES (?,?,?,?,?)",
           (name.lower(), name, waiting["salt"], waiting["hash"], email)))
    return name, None


# ---------------------------------------------------------------- Administrador

@functools.lru_cache(maxsize=4096)
def country_of(ip):
    """Country of an IP using the local database (geoip-bin package): IPs never leave the server."""
    import subprocess
    if not ip:
        return "-"
    try:
        line = subprocess.run(["geoiplookup", ip], capture_output=True, text=True, timeout=5).stdout.splitlines()[0]
    except (OSError, IndexError, subprocess.SubprocessError):
        return "?"
    name = line.split(": ", 1)[-1]
    return "Unknown" if "not found" in name else name.split(", ", 1)[-1]


def players(accounts):
    """(rows (user, email, last seen, ip, country), [(country, count)]) for the administrator."""
    rows, countries = [], {}
    for a in sorted(accounts, key=lambda a: a["name"].lower()):
        seen, ip = max((a["seen"], a["ip"]), (a["webseen"], a["webip"]))
        country = country_of(ip)
        countries[country] = countries.get(country, 0) + 1
        when = time.strftime("%Y-%m-%d %H:%M", time.gmtime(seen)) if seen else "-"
        rows.append((a["name"], a["email"] or "-", when, ip or "-", country))
    return rows, sorted(countries.items(), key=lambda item: -item[1])


def admin_report():
    """python3 accounts.py admin: registered players and countries. Read only."""
    import sqlite3
    source = sqlite3.connect(f"file:{DATA_FILE.as_posix()}?mode=ro", uri=True)
    source.row_factory = sqlite3.Row
    rows, countries = players(source.execute("SELECT * FROM accounts").fetchall())
    print(f"{'USER':16}{'EMAIL':32}{'LAST SEEN (UTC)':18}{'IP':17}COUNTRY")
    for name, email, when, ip, country in rows:
        print(f"{name:16}{email:32}{when:18}{ip:17}{country}")
    print(f"\nTOTAL PLAYERS: {len(rows)}\n\nPLAYERS BY COUNTRY (last connection)")
    for country, total in countries:
        print(f"{total:5}  {country}")


def set_admin(name, value):
    """python3 accounts.py admin-add NAME / admin-remove NAME. Only from the server itself."""
    import sqlite3
    source = sqlite3.connect(DATA_FILE)
    with source:
        changed = source.execute("UPDATE accounts SET admin = ? WHERE key = ?", (value, name.lower())).rowcount
    print(("OK: " + name + (" is now an administrator." if value else " is no longer an administrator."))
          if changed else "No account with that name.")


def set_coadmin(name, value):
    write(("UPDATE accounts SET admin = ? WHERE key = ? AND admin != 1", (2 if value else 0, name.lower())))


def admin_page(handler, me, token, message=""):
    accounts = query("SELECT * FROM accounts")
    rows, countries = players(accounts)
    level = {a["name"]: a["admin"] for a in accounts}
    owner = me["admin"] == 1

    def role(name):
        text = {1: "Owner", 2: "Co-admin"}.get(level[name], "Player")
        if not owner or level[name] == 1:
            return text
        action, label = ("coadmin-remove", "Remove co-admin") if level[name] == 2 else ("coadmin-add", "Make co-admin")
        return (f"{text} <form class=i method=post action=/web/{action}><input type=hidden name=t value={token}>"
                f"<input type=hidden name=quien value='{html.escape(name)}'><button>{label}</button></form>")

    def table(head, lines, extra=()):
        return ("<div class=wide><table><tr>" + "".join(f"<th>{h}</th>" for h in head) + "</tr>"
                + "".join("<tr>" + "".join(f"<td>{html.escape(str(c))}</td>" for c in line)
                          + (f"<td>{extra[i]}</td>" if extra else "") + "</tr>" for i, line in enumerate(lines))
                + "</table></div>")

    page(handler,
         f"<section><h2>Players: {len(rows)}</h2>"
         + table(("User", "Email", "Last seen (UTC)", "IP", "Country", "Role"), rows[:1000],
                 [role(row[0]) for row in rows[:1000]])
         + "</section><section><h2>By country (last connection)</h2>" + table(("Country", "Players"), countries)
         + "</section><p><a href=/web>Back to my account</a></p>", message=message)


def mail_setup():
    """python3 accounts.py: asks for the mail account, sends a test and saves it."""
    import getpass
    print("Email account that will send the codes (Gmail: use an app password).")
    config = {"host": input("SMTP server [smtp.gmail.com]: ").strip() or "smtp.gmail.com", "port": 587,
              "user": input("Email address: ").strip(),
              "password": getpass.getpass("App password (hidden): ").replace(" ", "")}
    send_mail(config, config["user"], "OpenJam mail test", "Mail is working.\n")
    MAIL_FILE.touch(mode=0o600)
    os.chmod(MAIL_FILE, 0o600)
    MAIL_FILE.write_text(json.dumps(config), encoding="utf-8")
    if hasattr(os, "chown"):
        owner = HERE.stat()
        os.chown(MAIL_FILE, owner.st_uid, owner.st_gid)
    print("OK: test email sent and settings saved.")


def played(one, two):
    a, b = one.lower(), two.lower()
    if partner(a) == b and partner(b) == a:  # the invitation has been used
        pairs.pop(a, None)
        pairs.pop(b, None)
    """Matchmaking put these two together: they become each other's recent players."""
    a, b = one.lower(), two.lower()
    if a != b and get(a) and get(b) and not blocked(a, b):
        now = time.time()
        write(*[("INSERT OR REPLACE INTO recent VALUES (?,?,?)", row) for row in ((a, b, now), (b, a, now))])


def blocked_by(key):
    return [r[0] for r in query("SELECT other FROM blocks WHERE owner = ? ORDER BY at", (key,))]


def blocked(one, two):
    """True if either one blocked the other (a block works both ways)."""
    a, b = one.lower(), two.lower()
    return bool(query("SELECT 1 FROM blocks WHERE (owner = ? AND other = ?) OR (owner = ? AND other = ?) LIMIT 1",
                      (a, b, b, a)))


def recent_for(key):
    """Recently played with and still possible to add."""
    skip = set(friends_of(key)) | set(requests_for(key)) | set(blocked_by(key))
    names = [r[0] for r in query("SELECT other FROM recent WHERE key = ? ORDER BY at DESC LIMIT 20", (key,))]
    return [k for k in names if k not in skip and key not in requests_for(k) and get(k)][:5]


def delete(key):
    """Deletes the account and everything that mentions it. The name becomes free."""
    write(("DELETE FROM accounts WHERE key = ?", (key,)),
          ("DELETE FROM friends WHERE a = ? OR b = ?", (key, key)),
          ("DELETE FROM requests WHERE target = ? OR sender = ?", (key, key)),
          ("DELETE FROM recent WHERE key = ? OR other = ?", (key, key)),
          ("DELETE FROM blocks WHERE owner = ? OR other = ?", (key, key)))
    for name, (mate, _) in list(pairs.items()):
        if key in (name, mate):
            del pairs[name]
    leave_room(key, "left")
    invites.pop(key, None)
    for waiting in invites.values():
        waiting.pop(key, None)
    for pair in [p for p in arena if key in p]:
        del arena[pair]
    joins.pop(key, None)
    for table in (invite_n, accepted):
        for pair in [p for p in table if key in p]:
            del table[pair]
    for sid, session in list(web_sessions.items()):
        if session[0] == key:
            del web_sessions[sid]


def too_many(ip, limit=20, seconds=600):
    now = time.time()
    with lock:
        recent = [t for t in attempts.get(ip, []) if t > now - seconds]
        recent.append(now)
        attempts[ip] = recent
    return len(recent) > limit


# ---------------------------------------------------------------- The game

def game_login(data, ip):
    """The game's POST /players. Returns True and authorises the IP if username and password are correct."""
    name, password = data.pop("usuario", ""), data.pop("clave", "")
    if too_many("juego " + ip, limit=30):
        return False
    with lock:
        account = check_game(name, password)
        if not account:
            return False
        write(("UPDATE accounts SET xuid = ?, ip = ?, seen = ? WHERE key = ?",
               (str(data.get("xuid", "")).upper(), ip, time.time(), account["key"])))
    data["gamertag"] = account["name"]
    return True


def authorized(ip):
    limit = time.time() - AUTH_HOURS * 3600
    return bool(query("SELECT 1 FROM accounts WHERE ip = ? AND seen > ? LIMIT 1", (ip, limit)))


def voice_name(ip, name):
    """Account name for voice chat, only if it really signed in from that IP; otherwise None."""
    limit = time.time() - AUTH_HOURS * 3600
    rows = query("SELECT name FROM accounts WHERE key = ? AND ip = ? AND seen > ? LIMIT 1", (name.lower(), ip, limit))
    return rows[0][0] if rows else None


def account_for(xuid, ip):
    """Name of the account that signed in with that XUID from that IP, or None."""
    limit = time.time() - AUTH_HOURS * 3600
    rows = query("SELECT name FROM accounts WHERE xuid = ? AND ip = ? AND seen > ? ORDER BY seen DESC LIMIT 1",
                 (f"{int(xuid):016X}", ip, limit))
    return rows[0][0] if rows else None


def game_closed(name):
    """This player's game was closed: no invitation from or to them stays pending."""
    key = name.lower()
    with lock:
        invites.pop(key, None)
        for senders in invites.values():
            senders.pop(key, None)
        joins.pop(key, None)
        for table in (arena, accepted, invite_n):
            for pair in [p for p in table if key in p]:
                if table is accepted and pair[0] == key:
                    joins.pop(pair[1], None)    # entry to their room not picked up yet
                del table[pair]
        for one, (mate, _) in list(pairs.items()):
            if key in (one, mate):
                del pairs[one]
        for room in rooms.values():
            room["invites"].pop(key, None)
            if room["leader"] == key:
                room["invites"].clear()


def lobby_mode(name, mode):
    with lock:
        lobby_modes[name.lower()] = mode


def room_closed(name):
    """The host closed their room: unaccepted invitations to it are no longer valid."""
    key = name.lower()
    with lock:
        for guest, host in [p for p in arena if p[1] == key]:
            del arena[(guest, host)]
            invites.get(guest, {}).pop(key, None)


def search_cancelled(name):
    """An inviter who stops searching withdraws the match invitations nobody accepted yet."""
    key = name.lower()
    with lock:
        for target, senders in list(invites.items()):
            if key not in senders or (target, key) in arena or pairs.get(target, (None, 0))[0] == key:
                continue
            del senders[key]
            if pairs.get(key, (None, 0))[0] == target:
                del pairs[key]


def partner(name):
    entry = pairs.get(name)
    return entry[0] if entry and entry[1] > time.time() else None


def direct(key, other, text):
    """Private message to a connected friend. Returns the notice for the sender."""
    text = " ".join(str(text).split())[:CHAT_MAX]
    if not text:
        return ""
    account = get(other)
    if not account or other not in friends_of(key) or blocked(key, other):
        return "You can only message your friends."
    if other not in connected():
        return f"{account['name']} is offline."
    now = time.time()
    if now - direct_last.get(key, 0) < CHAT_GAP:
        return "Wait a moment before sending again."
    direct_last[key] = now
    waiting = inbox.setdefault(other, [])
    waiting.append((key, text))
    del waiting[:-10]
    return f"Message sent to {account['name']}."


def same_edition(one, two):
    """False only if both are known to have different editions open (base game or a mod)."""
    a, b = editions.get(one.lower()), editions.get(two.lower())
    return not a or not b or a == b


def can_match(one, two):
    """Someone who agreed to play with a friend is only matched with them; the rest, among themselves."""
    if not same_edition(one, two):
        return False
    one, two = one.lower(), two.lower()
    if blocked(one, two):
        return False
    a, b = partner(one), partner(two)
    return (a == two and b == one) if (a or b) else True


# ---------------------------------------------------------------- Rooms (up to 8, in memory)

def _room(key):
    return rooms.get(room_of.get(key, 0))


def same_room(one, two):
    room = _room(one)
    return bool(room) and two in room["members"]


def can_join(key, other):
    """True if key sees Join on other: they have a room and it is public or there is a live invitation."""
    room = _room(other)
    return bool(room) and (not room["private"] or room["invites"].get(key, 0) >= time.time())


def _say(room, text, sender=""):
    """Room message; empty sender = system notice."""
    room["seq"] += 1
    room["chat"].append((room["seq"], sender, text))
    del room["chat"][:-CHAT_KEEP]


def _name(key):
    account = get(key)
    return account["name"] if account else key


def leave_room(key, how="left"):
    """Removes key from their room. The leader role passes to the oldest member; an empty room is deleted."""
    room = _room(key)
    room_of.pop(key, None)
    if not room:
        return
    room["members"].remove(key)
    if not room["members"]:
        rooms.pop(room["id"], None)
        return
    _say(room, f"{_name(key)} {how}.")
    if room["leader"] == key:
        room["leader"] = room["members"][0]
        _say(room, f"{_name(room['leader'])} is now the leader.")


def _join_room(key, room):
    leave_room(key)
    room["members"].append(key)
    room["invites"].pop(key, None)
    room["banned"].discard(key)
    room_of[key] = room["id"]
    _say(room, f"{_name(key)} joined.")


def prune_rooms():
    """Removes from rooms anyone who stopped asking for their list (closed the game), and expired invitations."""
    now = time.time()
    for key in [k for k in room_of if presence.get(k, 0) < now - ROOM_IDLE_SECONDS]:
        leave_room(key, "disconnected")
    for room in rooms.values():
        for target in [t for t, until in room["invites"].items() if until < now]:
            del room["invites"][target]


def clean_text(text):
    """ASCII plus n-tilde; no tabs or line breaks. Returns '' if nothing is left."""
    out = "".join(c for c in str(text) if 32 <= ord(c) < 127 or c in "ñÑ")
    return " ".join(out.split())[:CHAT_MAX]


def room_act(key, action, other, data):
    """Room actions. Returns the message for whoever asked."""
    now = time.time()
    room = _room(key)
    if action == "sala_salir":
        leave_room(key)
        return "You left the room."
    if action == "sala_chat":
        if not room:
            return "You are not in a room."
        text = clean_text(data.get("texto", ""))
        if not text:
            return ""
        if now - chat_last.get(key, 0) < CHAT_GAP:
            return "Slow down."
        chat_last[key] = now
        _say(room, text, key)
        return ""
    if action in ("sala_privada", "sala_publica"):
        if not room:
            return "You are not in a room."
        if room["leader"] != key:
            return "Only the leader can change access."
        private = action == "sala_privada"
        if room["private"] != private:
            room["private"] = private
            _say(room, "The room is now private: invitation only." if private else "The room is now public.")
        return ""
    friend = get(other)
    if not friend or other == key:
        return "Player not found."
    if blocked(key, other):
        return "You have them blocked." if other in blocked_by(key) else "Player not found."
    if action == "sala_invitar":
        if other not in friends_of(key) and not same_room(key, other):
            return "You need to be friends first."
        if not room:
            _room_ids[0] += 1
            room = rooms[_room_ids[0]] = {"id": _room_ids[0], "leader": key, "members": [], "invites": {},
                                          "banned": set(), "chat": [], "seq": 0,
                                          "private": False}
            room["members"].append(key)
            room_of[key] = room["id"]
        if other in room["members"]:
            return f"{friend['name']} is already in the room."
        if len(room["members"]) + len(room["invites"]) >= ROOM_MAX:
            return "The room is full."
        room["invites"][other] = now + ROOM_INVITE_SECONDS
        room["banned"].discard(other)
        return f"Room invitation sent to {friend['name']}."
    if action in ("sala_aceptar", "sala_rechazar"):
        target = _room(other)
        if not target or target["invites"].get(key, 0) < now:
            return "That invitation has expired."
        if action == "sala_rechazar":
            del target["invites"][key]
            return "Invitation declined."
        if len(target["members"]) >= ROOM_MAX:
            return "The room is full."
        _join_room(key, target)
        return "You joined the room."
    if action == "sala_unirse":
        target = _room(other)
        if other not in friends_of(key) or not target:
            return "That person is not in a room."
        if key in target["members"]:
            return "You are already in that room."
        if not can_join(key, other):
            return "That room is private: you need an invitation."
        if key in target["banned"]:
            return "You were removed from that room: you need an invitation."
        if len(target["members"]) >= ROOM_MAX:
            return "The room is full."
        _join_room(key, target)
        return "You joined the room."
    if action == "sala_expulsar":
        if not room or room["leader"] != key:
            return "Only the leader can kick."
        if other not in room["members"]:
            return "That person is not in the room."
        room["banned"].add(other)
        leave_room(other, "was removed")
        return "Done."
    return ""


def room_lines(key, since):
    """Room lines for the list: Q (leader), N (members), QI (invitations) and C (new chat)."""
    lines = []
    room = _room(key)
    if room:
        lines.append(f"Q\t{_name(room['leader'])}\t{room['id']}\t{int(room['private'])}")
        here = connected()
        for member in room["members"]:
            lines.append(f"N\t{_name(member)}\t{int(member == room['leader'])}\t{int(member in here)}")
        news = [m for m in room["chat"] if m[0] > since and (not m[1] or not blocked(key, m[1]))]
        for seq, sender, text in news[-CHAT_PER_REPLY:]:
            lines.append(f"C\t{seq}\t{_name(sender) if sender else '*'}\t{text}")
        lines.append(f"CS\t{room['seq']}")
    now = time.time()
    for other_room in rooms.values():
        if other_room["invites"].get(key, 0) > now and other_room["leader"] != key and not blocked(key, other_room["leader"]):
            lines.append(f"QI\t{_name(other_room['leader'])}")
    return lines


# ---------------------------------------------------------------- Friends from inside the game

def connected():
    now = time.time()
    return online() | {k for k, when in list(presence.items()) if when > now - PRESENCE_SECONDS}


def game_friends(data, ip):
    """POST /amigos. Returns (HTTP code, text). Tab-separated lines: that is what the game reads.
    accion=entrar (usuario, clave) gives a token; everything else uses it: lista, buscar, confirmar, rechazar,
    invitar, aceptar, ignorar, cancelar, quitar."""
    action = str(data.get("accion", ""))
    if action == "entrar":
        if too_many("juego " + ip, limit=30):
            return 429, ""
        with lock:
            account = check_game(data.get("usuario", ""), data.get("clave", ""))
        if not account:
            return 401, ""
        limit = time.time() - AUTH_HOURS * 3600
        for old, (_, when) in list(tokens.items()):
            if when < limit:
                del tokens[old]
        token = secrets.token_urlsafe(24)
        tokens[token] = (account["key"], time.time())
        return 200, f"T\t{token}\nU\t{account['name']}\n"
    with lock:
        key, when = tokens.get(str(data.get("token", "")), ("", 0))
        if when < time.time() - AUTH_HOURS * 3600 or not get(key):
            return 401, ""
        presence[key] = time.time()
        edition = " ".join(str(data.get("edicion", "")).split())[:24]
        if edition:
            editions[key] = edition
        else:
            editions.pop(key, None)  # an older game does not send it
        prune_rooms()
        lines = []
        if action.startswith("sala_"):
            message = room_act(key, action, str(data.get("quien", "")).strip().lower(), data)
            if message:
                lines.append(f"M\t{message}")
        elif action == "mensaje":
            message = direct(key, str(data.get("quien", "")).strip().lower(), data.get("texto", ""))
            lines.append(f"M\t{message}")
        elif action != "lista":
            message = act(key, action, str(data.get("quien", "")).strip().lower(), str(data.get("texto", "")))
            if action in ("invitar", "aceptar", "cancelar", "rechazar", "arena_fuera"):
                print(time.strftime("%H:%M:%S"), f"FRIENDS: {key} {action} {data.get('quien', '')}: {message}", flush=True)
            if message:
                lines.append(f"M\t{message}")
        here, now = connected(), time.time()

        def name(k):
            account = get(k)
            return account["name"] if account else None

        for k in friends_of(key):
            if name(k):
                state = status_of(k) or ("sala" if k in room_of else "")
                lines.append(f"A\t{name(k)}\t{int(k in here)}\t{state}\t{int(can_join(key, k))}")
        lines += [f"E\t{name(k)}\t{editions[k]}" for k in friends_of(key) if k in here and k in editions and name(k)]
        lines += [f"D\t{name(k)}\t{text}" for k, text in inbox.pop(key, [])
                  if name(k) and not blocked(key, k)]
        lines += [f"S\t{name(k)}" for k in requests_for(key) if name(k)]
        lines += [f"I\t{name(k)}" + ("\tarena" if (key, k) in arena else "")
                  for k, until in invites.get(key, {}).items() if until > now and name(k)]
        join, until = joins.pop(key, ("", 0))
        if until > now:
            lines.append(f"J\tarena\t{join}")
        lines += [f"IN\t{name(k)}\t{invite_n[(key, k)]}"
                  for k, until in invites.get(key, {}).items() if until > now and name(k) and (key, k) in invite_n]
        # for the host of an Arena: who is awaited (0) and who has just accepted (1)
        lines += [f"W\t{name(guest)}\t0" for guest, host in list(arena)
                  if host == key and invites.get(guest, {}).get(key, 0) > now and name(guest)]
        lines += [f"W\t{name(guest)}\t1" for (host, guest), until in list(accepted.items())
                  if host == key and until > now and name(guest)]
        lines += [f"R\t{name(k)}" for k in recent_for(key)]
        lines += [f"B\t{name(k)}" for k in blocked_by(key) if name(k)]
        lines += [f"V\t{n}" for n in rivals(key)]
        try:
            since = int(data.get("desde", 0))
        except (TypeError, ValueError):
            since = 0
        lines += room_lines(key, since)
        if key in lobby_modes:
            lines.append(f"LM\t{lobby_modes[key]}")
        mate = partner(key)
        if mate and name(mate):
            lines.append(f"P\t{name(mate)}\t{int(partner(mate) == key)}")
    if action == "aceptar" and on_paired:  # outside the lock: blaze uses its own
        on_paired()
    if i18n.wants_spanish(data.get("lang")):
        lines = [i18n.game_line(line) for line in lines]
    return 200, "".join(line + "\n" for line in lines)


# ---------------------------------------------------------------- Pagina web

STYLE = (
    "body{font:16px system-ui,sans-serif;margin:0;background:radial-gradient(circle at 50% -10%,#3a1608,#0d0d12 60%) fixed;"
    "color:#eee}main{max-width:44rem;margin:auto;padding:1.5rem 1rem 3rem}header{text-align:center}"
    "h1{margin:.4rem 0 0;font-size:2rem;letter-spacing:.06em}h1 b{color:#ff7a1a}h2{margin-top:0;font-size:1.15rem}"
    ".sub{color:#aaa;margin:.2rem 0 1.2rem}.games{display:flex;gap:.8rem;justify-content:center;flex-wrap:wrap;margin:1rem 0}"
    ".game{background:#17171f;border:1px solid #2c2c38;border-radius:.8rem;padding:.8rem;width:11rem}"
    ".game svg{width:72px;height:72px}.game small{display:block;color:#999}"
    ".soon{opacity:.6;border-style:dashed}.cols{display:flex;gap:1rem;flex-wrap:wrap;align-items:flex-start}"
    "section{background:#17171f;border:1px solid #2c2c38;border-radius:.8rem;padding:1rem;margin:0 0 1rem;flex:1 1 17rem}"
    "label{display:block;margin:.5rem 0;color:#ccc;font-size:.92rem}"
    "input,button{font:inherit;padding:.5rem .65rem;border-radius:.45rem;border:1px solid #45455a;background:#0f0f15;color:#eee}"
    "input:not([type=checkbox]):not([type=hidden]){display:block;box-sizing:border-box;width:100%;margin-top:.2rem}"
    "section>form:not(.i) input{margin-bottom:.4rem}button{background:#d4551a;border:0;cursor:pointer;font-weight:600}"
    ".wide{overflow-x:auto}table{border-collapse:collapse;width:100%;font-size:.85rem}"
    "th,td{text-align:left;padding:.3rem .5rem;border-bottom:1px solid #2c2c38;white-space:nowrap}"
    "form.i{display:inline}li{margin:.35rem 0}.m{background:#2a1c10;border:1px solid #7a4a1c;color:#ffc98a;"
    "border-radius:.5rem;padding:.6rem .8rem}a{color:#ffb066}footer{color:#777;font-size:.8rem;text-align:center;margin-top:1.5rem}")

# Our own logos (drawn here, no one's trademarks). For a new game: another entry in GAMES.
BALL_LOGO = ("<svg viewBox='0 0 72 72' role=img aria-label='Flaming basketball'>"
             "<path fill='#ffb000' d='M4 40c10 0 9-9 16-12-1 6 3 7 5 6-1-12 9-17 13-28 2 10 9 11 11 18 3-2 4-5 3-9 9 8 14 16 13 26z'/>"
             "<circle cx='40' cy='44' r='24' fill='#e8621a' stroke='#3b1503' stroke-width='2.5'/>"
             "<path fill='none' stroke='#3b1503' stroke-width='2.5' d='M16 44h48M40 20v48M23 27c11 9 11 25 0 34M57 27c-11 9-11 25 0 34'/></svg>")
BAT_LOGO = ("<svg viewBox='0 0 72 72' role=img aria-label='Bat and baseball'>"
            "<path fill='#c8883c' stroke='#4a2a0c' stroke-width='2' d='M10 56l6 6 8-10c12-9 26-24 34-36 4-6-3-12-8-8C38 17 24 32 17 45z'/>"
            "<circle cx='13' cy='59' r='6' fill='#8a5522'/>"
            "<circle cx='52' cy='52' r='15' fill='#f4f1e8' stroke='#777' stroke-width='1.5'/>"
            "<path fill='none' stroke='#d22' stroke-width='2' stroke-dasharray='3 2' d='M43 41c7 6 7 16 0 22M61 41c-7 6-7 16 0 22'/></svg>")
GAMES = ((BALL_LOGO, "Arcade Basketball", "Online now", ""),
         (BAT_LOGO, "Arcade Baseball", "Coming soon", " soon"))
ICON = ("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'%3E"
        "%3Ccircle cx='8' cy='8' r='7' fill='%23e8621a'/%3E%3C/svg%3E")


def page(handler, body, cookie=None, message=""):
    spanish = i18n.wants_spanish(handler.headers.get("Accept-Language"))
    if spanish:
        message = i18n.message(message)
    games = "".join(f"<div class='game{extra}'>{logo}<div>{title}</div><small>{state}</small></div>"
                    for logo, title, state, extra in GAMES)
    text = (f"<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
            f"<title>SERVER OPENJAM</title><link rel=icon href=\"{ICON}\"><style>{STYLE}</style><main>"
            "<header><h1>SERVER <b>OPENJAM</b></h1><p class=sub>One account for online play, friends and rooms</p>"
            f"<div class=games>{games}</div></header>"
            + (f"<p class=m role=status>{html.escape(message)}</p>" if message else "") + body
            + "<footer><a href=/web/privacy>Privacy</a> · Independent fan project. Not affiliated with or endorsed by "
              "any game publisher or sports league.</footer></main>")
    if spanish:
        text = i18n.web(text)
    raw = text.encode()
    handler.send_response(200)
    handler.send_header("Content-Type", "text/html; charset=utf-8")
    handler.send_header("Content-Length", str(len(raw)))
    secure = getattr(handler, "secure", False)
    handler.send_header("X-Frame-Options", "DENY")
    handler.send_header("X-Content-Type-Options", "nosniff")
    handler.send_header("Referrer-Policy", "no-referrer")
    handler.send_header("Cache-Control", "no-store")
    handler.send_header("Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; img-src data:; "
                        "form-action 'self'; frame-ancestors 'none'; base-uri 'none'")
    if cookie is not None:
        handler.send_header("Set-Cookie", f"s={cookie}; Path=/web; HttpOnly; SameSite=Strict" + ("; Secure" if secure else ""))
    handler.end_headers()
    handler.wfile.write(raw)


def field(name, label, kind="text", auto="off", extra=""):
    return f"<label>{label}<input name={name} type={kind} autocomplete={auto} required {extra}></label>"


def front(handler, message="", cookie=None):
    page(handler,
         "<div class=cols><section><h2>Sign in</h2><form method=post action=/web/entrar>"
         + field("usuario", "Username", auto="username")
         + field("clave", "Password", "password", "current-password")
         + "<button>Sign in</button></form></section>"
           "<section><h2>Create account</h2><form method=post action=/web/crear>"
         + field("usuario", "Username (3 to 15)", auto="username", extra="maxlength=15")
         + field("correo", "Email", "email", "email", "maxlength=254")
         + field("clave", "Password (8 or more)", "password", "new-password", "minlength=8 maxlength=64")
         + field("clave2", "Repeat password", "password", "new-password", "minlength=8 maxlength=64")
         + ("" if mail_config() else field("codigo", "Invite code"))
         + "<label><input type=checkbox name=edad value=1 required> I am 13 or older and accept the "
           "<a href=/web/privacy>privacy policy</a></label>"
           "<button>Create account</button></form></section></div>"
           + ("" if getattr(handler, "secure", False) else
            "<p class=sub>This connection is not encrypted: use a password you do not use anywhere else.</p>"),
         cookie, message)


def confirm(handler, email, message):
    page(handler,
         "<section><h2>Check your email</h2><p>We sent a code to <b>" + html.escape(email) + "</b>. "
         "Look in spam too.</p><form method=post action=/web/confirm>"
         f"<input type=hidden name=correo value='{html.escape(email)}'>"
         + field("codigo", "Code", auto="one-time-code", extra="inputmode=numeric maxlength=6")
         + "<button>Confirm</button></form><p><a href=/web>Start again</a></p></section>", message=message)


def privacy(handler):
    page(handler,
         "<section><h2>Privacy policy</h2><p>This server stores only what online play needs:</p><ul>"
         "<li>A hashed game key, if you download your game file.</li>"
         "<li>Your username and email address (used to send your sign-up code).</li><li>A salted hash of your password, never the password itself.</li>"
         "<li>Your in-game player ID, last IP address and last sign-in time.</li>"
         "<li>Your friends, friend requests, blocked players and recent players.</li></ul>"
         "<p>The server owner and co-administrators can see your username, email, IP address and country.</p>"
         "<p>Room chat is kept in memory only and is lost when the server restarts. Server logs are used to fix "
         "problems and to count players by country. Your data is not sold or shared.</p><p>You can delete your account at any time from your "
         f"account page. Daily backups are removed after {BACKUP_KEEP} days.</p>"
         "<p>You must be 13 or older to create an account.</p><p><a href=/web>Back</a></p></section>")


def panel(handler, key, token, message="", cookie=None):
    me = get(key)
    here = connected()

    def button(action, who, label):
        return (f"<form class=i method=post action=/web/{action}><input type=hidden name=t value={token}>"
                f"<input type=hidden name=quien value='{html.escape(who)}'><button>{label}</button></form>")

    def label(k):
        return html.escape(get(k)["name"]) + (" 🟢" if k in here else " ⚪")

    mate = partner(key)
    body = f"<section><p>Hi, <b>{html.escape(me['name'])}</b> {button('salir', '', 'Sign out')}</p>"
    if me["admin"]:
        body += "<p><a href=/web/admin>Admin: players and countries</a></p>"
    if mate:
        ready = partner(mate) == key
        body += (f"<p class=m>Match with {label(mate)}: "
                 + ("you are both ready. Start a quick match in the game." if ready else "waiting for a reply.")
                 + f" {button('cancelar', mate, 'Cancel')}</p>")
    now = time.time()
    pending = [k for k, until in invites.get(key, {}).items() if until > now and get(k)]
    if pending:
        body += "<h2>Game invites</h2><ul>" + "".join(
            f"<li>{label(k)} {button('aceptar', k, 'Play')}</li>" for k in pending) + "</ul>"
    asking = requests_for(key)
    if asking:
        body += "<h2>Friend requests</h2><ul>" + "".join(
            f"<li>{label(k)} {button('confirmar', k, 'Accept')} {button('rechazar', k, 'Decline')}</li>"
            for k in asking) + "</ul>"
    body += "<h2>Friends</h2><ul>" + ("".join(
        f"<li>{label(k)} {button('invitar', k, 'Invite to play')} {button('quitar', k, 'Remove')}</li>"
        for k in friends_of(key)) or "<li>No friends yet.</li>") + "</ul>"
    recent = recent_for(key)
    if recent:
        body += "<h2>Recent players</h2><ul>" + "".join(
            f"<li>{label(k)} {button('buscar', k, 'Add friend')}</li>" for k in recent) + "</ul>"
    body += ("<h2>Find a player</h2><form method=post action=/web/buscar>"
             f"<input type=hidden name=t value={token}><input name=quien required placeholder=Username> "
             "<button>Send request</button></form></section>")
    body += ("<section><h2>Your game file</h2><p>Download it and put it in the game folder, replacing "
             "openjam_online.ini. The same file works on all your devices. Downloading again makes a new game key "
             f"and the old file stops working.</p><form method=post action=/web/ini><input type=hidden name=t value={token}>"
             "<button>Download openjam_online.ini</button></form></section>")
    body += (f"<div class=cols><section><h2>Email</h2><p>{html.escape(me['email']) or 'No email yet.'}</p>"
             f"<form method=post action=/web/correo><input type=hidden name=t value={token}>"
             + field("correo", "New email", "email", "email", "maxlength=254")
             + field("clave", "Your password", "password", "current-password")
             + "<button>Save email</button></form></section>")
    body += ("<section><h2>Delete my account</h2><p>Removes your username, email, friends and requests. This cannot "
             f"be undone.</p><form method=post action=/web/borrar><input type=hidden name=t value={token}>"
             + field("clave", "Type your password to confirm", "password", "current-password")
             + "<button>Delete forever</button></form></section></div>")
    page(handler, body, cookie, message)


def act(key, action, other, text=""):
    """Panel actions. Returns the message to show.
    text is only used when inviting: "arena:<120 hex>" invites to the Arena room you are already in."""
    friend = get(other)
    if action == "cancelar":
        mate = pairs.pop(key, (None, 0))[0]
        if mate:                                    # the friend is freed too
            if pairs.get(mate, (None, 0))[0] == key:
                del pairs[mate]
            invites.get(mate, {}).pop(key, None)
        return "Done."
    if action == "arena_fuera":  # the host left their Arena: nobody can join now
        for guest, host in [p for p in arena if p[1] == key]:
            del arena[(guest, host)]
            invites.get(guest, {}).pop(key, None)
        return ""
    if not friend or other == key:
        return "Player not found."
    if action == "desbloquear":
        write(("DELETE FROM blocks WHERE owner = ? AND other = ?", (key, other)))
        return "Done."
    if action == "bloquear":
        # friendship, requests, invitations and pairing with that person; the current match is not cut
        write(("INSERT OR IGNORE INTO blocks VALUES (?,?,?)", (key, other, time.time())),
              ("DELETE FROM friends WHERE (a = ? AND b = ?) OR (a = ? AND b = ?)", (key, other, other, key)),
              ("DELETE FROM requests WHERE (target = ? AND sender = ?) OR (target = ? AND sender = ?)",
               (key, other, other, key)),
              ("DELETE FROM recent WHERE (key = ? AND other = ?) OR (key = ? AND other = ?)", (key, other, other, key)))
        invites.get(key, {}).pop(other, None)
        invites.get(other, {}).pop(key, None)
        arena.pop((key, other), None)
        arena.pop((other, key), None)
        accepted.pop((key, other), None)
        accepted.pop((other, key), None)
        for one in (key, other):        # a room entry not picked up yet
            joins.pop(one, None)
        for one, two in ((key, other), (other, key)):
            if pairs.get(one, (None, 0))[0] == two:
                del pairs[one]
        return f"{friend['name']} is now blocked."
    if action in ("buscar", "confirmar", "invitar", "aceptar") and blocked(key, other):
        # whoever blocked knows it; the blocked one gets the usual answer for a user that does not exist
        return "You have them blocked." if other in blocked_by(key) else "Player not found."
    if action == "ignorar":
        invites.get(key, {}).pop(other, None)
        arena.pop((key, other), None)
        if partner(other) == key:
            pairs.pop(other, None)
        return "Invitation declined."
    until = time.time() + INVITE_MINUTES * 60
    if action == "buscar":
        if other in friends_of(key):
            return "You are already friends."
        if other in requests_for(key):
            return act(key, "confirmar", other)
        if len(requests_for(other)) < 50:
            write(("INSERT OR IGNORE INTO requests VALUES (?,?)", (other, key)))
        return f"Request sent to {friend['name']}."
    if action in ("confirmar", "rechazar"):
        if other not in requests_for(key):
            return "There is no request."
        statements = [("DELETE FROM requests WHERE target = ? AND sender = ?", (key, other))]
        if action == "confirmar":
            statements += [("INSERT OR IGNORE INTO friends VALUES (?,?)", pair) for pair in ((key, other), (other, key))]
        write(*statements)
        return "Done."
    if action == "quitar":
        write(("DELETE FROM friends WHERE (a = ? AND b = ?) OR (a = ? AND b = ?)", (key, other, other, key)))
        return "Done."
    if other not in friends_of(key) and not same_room(key, other):
        return "You need to be friends first."
    if action == "invitar":
        if text.startswith("arena:"):
            match = ARENA_RE.fullmatch(text)
            if not match:
                return "The invitation could not be sent."
            # No matchmaking for an Arena room (that is for Quick Match): only the invitation is stored
            for one, two in ((key, other), (other, key)):
                if pairs.get(one, (None, 0))[0] == two:
                    del pairs[one]
            joins.pop(other, None)      # the new one replaces whatever was left of the previous one
            accepted.pop((key, other), None)
            invite_n[(other, key)] = next(next_invite)
            invites.setdefault(other, {})[key] = time.time() + ARENA_INVITE_SECONDS
            arena[(other, key)] = match.group(1).upper()
            return f"Invitation to your Arena sent to {friend['name']}."
        arena.pop((other, key), None)
        if pairs.get(other, (None, 0))[0] == key:  # earlier pairing: they have to accept again
            del pairs[other]
        joins.pop(other, None)
        accepted.pop((key, other), None)
        invite_n[(other, key)] = next(next_invite)
        invites.setdefault(other, {})[key] = until
        pairs[key] = (other, until)
        return f"Invitation sent to {friend['name']}."
    if action == "aceptar":
        host = arena.pop((key, other), None)
        if invites.get(key, {}).pop(other, 0) < time.time():
            return "That invitation has expired."
        if host:
            xuids = [get(k)["xuid"] for k in (other, key)]
            if not all(re.fullmatch(r"[0-9A-F]{16}", x) for x in xuids):
                return "You both need to sign in from the game and invite again."
            joins[key] = (f"{host}:{xuids[0]}:{xuids[1]}", time.time() + JOIN_SECONDS)
            accepted[(other, key)] = time.time() + ACCEPTED_SECONDS
            return f"Joining {friend['name']}'s Arena."
        pairs[key] = (other, until)
        pairs[other] = (key, until)
        return "Done. Both of you start Quick Match in the game."
    return ""


def handle_web(handler, method):
    """Serves /web. Returns False if the request is not for the page."""
    path = handler.path.split("?")[0].rstrip("/")
    if not active or not (path == "" or path == "/web" or path.startswith("/web/")):
        return False
    action = path[5:] if path.startswith("/web/") else ""
    form = {}
    if method == "POST":
        length = min(int(handler.headers.get("Content-Length") or 0), 4096)
        form = {k: v[0] for k, v in parse_qs(handler.rfile.read(length).decode("utf-8", "replace")).items()}
    if action == "privacy":
        privacy(handler)
        return True
    ip = handler.client_address[0]
    # behind the HTTPS proxy on the same machine, the real IP and the encryption come in the headers
    handler.secure = ip == "127.0.0.1" and handler.headers.get("X-Forwarded-Proto") == "https"
    if handler.secure:
        ip = handler.headers.get("X-Forwarded-For", ip).split(",")[-1].strip()
    elif HTTPS_FILE.exists():
        handler.send_response(303)
        handler.send_header("Location", HTTPS_FILE.read_text(encoding="utf-8").strip() + "/web")
        handler.send_header("Content-Length", "0")
        handler.end_headers()
        return True
    cookie = dict(p.strip().split("=", 1) for p in handler.headers.get("Cookie", "").split(";") if "=" in p)
    session = web_sessions.get(cookie.get("s", ""))
    if session and time.time() - session[2] > AUTH_HOURS * 3600:
        session = None

    def enter(key, message):
        sid, token = secrets.token_urlsafe(24), secrets.token_urlsafe(16)
        web_sessions[sid] = (key, token, time.time())
        write(("UPDATE accounts SET webip = ?, webseen = ? WHERE key = ?", (ip, time.time(), key)))
        panel(handler, key, token, message, sid)

    if action == "admin" and method == "GET" and handler.secure and session:
        account = get(session[0])
        if account and account["admin"]:
            admin_page(handler, account, session[1])
            return True
    if (action in ("coadmin-add", "coadmin-remove") and method == "POST" and handler.secure and session
            and hmac.compare_digest(form.get("t", "").encode(), session[1].encode())):
        account = get(session[0])
        if account and account["admin"] == 1:
            set_coadmin(form.get("quien", "").strip(), action == "coadmin-add")
            admin_page(handler, account, session[1], "Saved.")
            return True

    with lock:
        if method == "POST" and action == "confirm":
            email = form.get("correo", "").strip().lower()
            if too_many(ip):
                confirm(handler, email, "Too many attempts. Wait a few minutes.")
            else:
                name, problem = finish_signup(email, form.get("codigo", ""))
                if name:
                    enter(name.lower(), "Account created. Now download your game file below.")
                elif problem == "Wrong code.":
                    confirm(handler, email, problem)
                else:
                    front(handler, problem)
        elif method == "POST" and action in ("entrar", "crear"):
            name, password = form.get("usuario", "").strip(), form.get("clave", "")
            if too_many(ip):
                front(handler, "Too many attempts. Wait a few minutes.")
            elif action == "entrar":
                account = check_password(name, password)
                if account:
                    enter(name.lower(), "")
                else:
                    front(handler, "Wrong username or password.")
            elif not mail_config() and not hmac.compare_digest(form.get("codigo", "").strip().encode(),
                                         INVITE_FILE.read_text(encoding="utf-8").strip().encode()):
                front(handler, "Wrong invite code.")
            elif form.get("edad") != "1":
                front(handler, "You must be 13 or older and accept the privacy policy.")
            elif password != form.get("clave2", ""):
                front(handler, "The passwords do not match.")
            elif not form.get("correo", "").strip():
                front(handler, "Enter your email.")
            elif mail_config():
                problem = start_signup(mail_config(), name, password, form["correo"],
                                       i18n.wants_spanish(handler.headers.get("Accept-Language")))
                if problem:
                    front(handler, problem)
                else:
                    confirm(handler, form["correo"].strip().lower(), "")
            else:
                problem = create(name, password, form["correo"])
                if problem:
                    front(handler, problem)
                else:
                    enter(name.lower(), "Account created. Now download your game file below.")
        elif not session or not get(session[0]):
            front(handler)
        elif method == "POST" and hmac.compare_digest(form.get("t", "").encode(), session[1].encode()):
            if action == "salir":
                web_sessions.pop(cookie.get("s", ""), None)
                front(handler, cookie="")
            elif action == "ini":
                if too_many("ini " + session[0], limit=10):
                    panel(handler, session[0], session[1], "Too many attempts. Wait a few minutes.")
                else:
                    host = (HTTPS_FILE.read_text(encoding="utf-8") if HTTPS_FILE.exists()
                            else "http://" + handler.headers.get("Host", "")).strip()
                    host = re.sub(r"[^A-Za-z0-9.-]", "", host.split("//")[-1].split(":")[0])
                    raw = game_file(session[0], host).encode()
                    handler.send_response(200)
                    handler.send_header("Content-Type", "application/octet-stream")
                    handler.send_header("Content-Disposition", "attachment; filename=openjam_online.ini")
                    handler.send_header("Content-Length", str(len(raw)))
                    handler.send_header("Cache-Control", "no-store")
                    handler.end_headers()
                    handler.wfile.write(raw)
            elif action == "borrar":
                if too_many(ip):
                    panel(handler, session[0], session[1], "Too many attempts. Wait a few minutes.")
                elif not check_password(session[0], form.get("clave", "")):
                    panel(handler, session[0], session[1], "Wrong password. Nothing was deleted.")
                else:
                    delete(session[0])
                    front(handler, "Account deleted.", cookie="")
            elif action == "correo":
                email = form.get("correo", "").strip().lower()
                if too_many(ip):
                    message = "Too many attempts. Wait a few minutes."
                elif not check_password(session[0], form.get("clave", "")):
                    message = "Wrong password. Email not changed."
                elif not EMAIL_RE.match(email) or email_taken(email, session[0]):
                    message = "That email address is not available."
                else:
                    write(("UPDATE accounts SET email = ? WHERE key = ?", (email, session[0])))
                    message = "Email saved."
                panel(handler, session[0], session[1], message)
            else:
                message = act(session[0], action, form.get("quien", "").strip().lower())
                panel(handler, session[0], session[1], message)
        else:
            panel(handler, session[0], session[1])
    return True


if __name__ == "__main__":
    import sys
    args = sys.argv[1:]
    if args == ["admin"]:
        admin_report()
    elif len(args) == 2 and args[0] in ("admin-add", "admin-remove"):
        set_admin(args[1], int(args[0] == "admin-add"))
    else:
        mail_setup()
