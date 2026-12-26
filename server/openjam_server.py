"""SERVER OPENJAM: online server for NBA JAM OFE.

It does three things and logs everything to captura.log:
  1. Answers like Xenia-WebServices (local HTTP) and says there is ONE game server: this PC.
  2. Listens on the usual ports (TCP and UDP) and stores the bytes that arrive.
  3. Watches with netstat which address and port the emulator tries to connect to.
"""

import json
import re
import socket
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import blaze
import accounts
import relay

HTTP_PORT = 36000
TCP_PORTS = [5077, 8008, 8999, 80, 443, 10443, 1000, 1001, 1002, 1004, 3074, 3659, 8080, 9946, 9988,
             10010, 10041, 10071, 11600, 17475, 17502, 18000, 30920, 42100,
             42125, 42127, 44125]
# No UDP listening here: the games talk to each other there and the server stole their messages.
SECOND_HTTP_PORT = 36001  # the second emulator (testing two games on one PC)
LOG_FILE = Path(__file__).with_name("captura.log")

log_lock = threading.Lock()
players = {}
machines_by_xuid = {}  # XUID -> machineId (over the internet two players may share a local IP)
sessions = {}  # Xbox sessions created, so the second player can query them
session_members = {}  # session id (lowercase) -> list of xuids (in join order) that have not left


def note_members(path, data):
    """Round 43: records who joins and leaves each session, to answer arbitration."""
    parts = path.split("/")
    if len(parts) < 5 or parts[2] != "sessions":
        return
    sid, action = parts[3].lower(), parts[4]
    xuids = [str(x).upper() for x in data.get("xuids", [])]
    members = session_members.setdefault(sid, [])  # in arrival order: the host joins first
    if action in ("join", "prejoin"):
        members.extend(x for x in xuids if x not in members)
    elif action == "leave":
        members[:] = [m for m in members if m not in xuids]


def machine_of(xuid):
    """machineId of the player's console (from POST /players); if unknown, a fixed one per xuid."""
    if xuid in machines_by_xuid:
        return machines_by_xuid[xuid]
    for p in players.values():
        if str(p.get("xuid", "")).upper() == xuid and p.get("machineId"):
            return str(p["machineId"]).upper()
    return "FA000000" + xuid[-8:]


def arbitration(sid):
    """What Xenia (XSessionArbitrationRegister) expects from GET .../sessions/<id>/arbitration:
    {"totalPlayers": n, "machines": [{"id": "<machineId hex>", "players": [{"xuid": "<hex>"}]}]}.
    Without "machines" the game gets 0 participants, retries and abandons the match (round 42)."""
    # Round 46: in join order (host first), as Xenia's real server does
    # (Array.from(session.players.keys())). Before it was alphabetical: always the Desktop first,
    # and when the Laptop was host both dropped after ~15 s.
    machines = {}
    for xuid in session_members.get(sid.lower(), []):
        machines.setdefault(machine_of(xuid), []).append({"xuid": xuid})
    return {"totalPlayers": sum(len(v) for v in machines.values()),
            "machines": [{"id": m, "players": v} for m, v in machines.items()]}


def remember_session(data):
    # the joiner sends the same session without being host: do not overwrite the host's data
    if data["sessionId"] in sessions:
        return
    public, private = data.get("publicSlotsCount", 0), data.get("privateSlotsCount", 0)
    sessions[data["sessionId"]] = {
        **data, "id": data["sessionId"], "xuid_online": data.get("xuid", "0"),
        "openPublicSlotsCount": public, "openPrivateSlotsCount": private,
        "filledPublicSlotsCount": 0, "filledPrivateSlotsCount": 0,
    }


def log(text):
    line = f"{time.strftime('%H:%M:%S')} {text}"
    with log_lock:
        print(line, flush=True)
        if LOG_FILE.exists() and LOG_FILE.stat().st_size > 50_000_000:  # so it does not fill the disk
            LOG_FILE.replace(LOG_FILE.with_suffix(".log.1"))
        with LOG_FILE.open("a", encoding="utf-8") as f:
            f.write(line + "\n")


def lan_ip():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))  # sends nothing, only picks the network card
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def arg_value(name):
    if name in sys.argv and sys.argv.index(name) + 1 < len(sys.argv):
        return sys.argv[sys.argv.index(name) + 1]
    return None


# --ip X.X.X.X: the public IP announced to the games (cloud server). In the cloud the
# machine only sees its private IP, so it listens on all (0.0.0.0) and announces the public one.
MY_IP = arg_value("--ip") or lan_ip()
BIND_IP = "0.0.0.0" if arg_value("--ip") else MY_IP
ON_WINDOWS = sys.platform.startswith("win")
HOME_NET = re.compile(r"^(192\.168\.|10\.|172\.(1[6-9]|2\d|3[01])\.)")
LAN_IP = lan_ip()


def ip_for(caller):
    """Server address announced to each game: the local one to home players (not every router
    lets the inside reach the public IP), the --ip one to everyone else."""
    return LAN_IP if arg_value("--ip") and HOME_NET.match(caller) else MY_IP


def dump(data):
    rows = []
    for i in range(0, min(len(data), 512), 16):
        chunk = data[i:i + 16]
        hexa = " ".join(f"{b:02x}" for b in chunk)
        text = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        rows.append(f"    {i:04x}  {hexa:<47}  {text}")
    return "\n".join(rows)


class Api(BaseHTTPRequestHandler):
    timeout = 30

    def refused(self, path):
        """With --accounts: only those who signed in with their account from the game use the API."""
        if not accounts.active or path in ("whoami", "players") or accounts.authorized(self.client_address[0]):
            return False
        self.reply(403, {})
        return True

    def reply(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def read_body(self):
        length = min(int(self.headers.get("Content-Length") or 0), 65536)
        return self.rfile.read(length) if length else b""

    def from_second(self):
        return self.server.server_address[1] == SECOND_HTTP_PORT

    def session_for_caller(self, session):
        """If the other game on the same PC asks, the host gets the different MAC."""
        if not relay.active:
            return session
        owner_is_second = relay.is_second(int(session.get("xuid_online", "0"), 16))
        if owner_is_second == self.from_second():
            return session
        return self.other_game(session)

    def other_game(self, data):
        """Other game's data: with the different MAC, the same as in the Blaze addresses."""
        if "macAddress" not in data:
            return data
        mac = relay.fake_mac(bytes.fromhex(data["macAddress"]), self.from_second())
        return {**data, "macAddress": mac.hex().upper()}

    def do_GET(self):
        if accounts.handle_web(self, "GET"):
            return
        path = self.path.strip("/")
        if self.refused(path):
            return
        log(f"API{' (game 2)' if self.from_second() else ''} GET /{path}")
        session_id = path.split("/sessions/")[1].split("/")[0] if "/sessions/" in path else ""
        if path == "whoami":
            # a game on another PC is answered with its own IP, not this one's
            caller = self.client_address[0]
            self.reply(200, {"address": ip_for(caller) if caller.startswith("127.") else caller})
        elif path.endswith("/arbitration") and session_id:
            answer = arbitration(session_id)
            log(f"API >>> arbitration for {session_id}: {json.dumps(answer)}")
            self.reply(200, answer)
        elif path.endswith("/ports"):
            moved = [{"port": relay.GAME_PORT, "mappedTo": relay.SECOND_PORT}]
            self.reply(200, {"connect": [], "bind": moved if self.from_second() else []})
        elif session_id.lower() in sessions:
            self.reply(200, self.session_for_caller(sessions[session_id.lower()]))
        elif path.endswith("/servers"):
            mine = ip_for(self.client_address[0])
            log(f"API >>> telling the game its server is {mine}")
            self.reply(200, [{"address": mine, "flags": 0, "description": "NBAJAM"}])
        else:
            self.reply(200, {})

    def do_POST(self):
        if accounts.handle_web(self, "POST"):
            return
        path = self.path.strip("/")
        if path == "amigos" and accounts.active:     # game friends list: not logged (carries the password)
            try:
                data = json.loads(self.read_body().rstrip(b"\0") or b"{}")
                code, text = accounts.game_friends(data, self.client_address[0])
            except (ValueError, AttributeError):
                code, text = 400, ""
            body = text.encode()
            self.send_response(code)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if self.refused(path):
            return
        raw = self.read_body()
        log(f"API POST /{path} ({len(raw)} bytes)")
        try:
            data = json.loads(raw.rstrip(b"\0") or b"{}")
        except ValueError:
            data = {}
        if path == "players":
            if accounts.active and not accounts.game_login(data, self.client_address[0]):
                log(f"ACCOUNTS: wrong username or password from {self.client_address[0]}")
                self.reply(401, {})
                return
            data.pop("usuario", None)
            data.pop("clave", None)  # the password is not stored with the player data
            if data.get("xuid") and data.get("machineId"):
                machines_by_xuid[str(data["xuid"]).upper()] = str(data["machineId"]).upper()
            address = data.get("hostAddress", "")
            if relay.active:
                # both have the same IP: keep each game separate
                address = relay.SEEN_BY_FIRST if self.from_second() else relay.SEEN_BY_SECOND
                if self.from_second() and data.get("xuid"):
                    relay.second_players.add(int(data["xuid"], 16))
                    log(f"    the second game is XUID {data['xuid']}")
            players[address] = data
            self.reply(201, {})
        elif path == "players/find":
            asked = data.get("hostAddress", "")
            found = players.get(asked, {})
            if relay.active and asked == MY_IP:  # asking about itself
                mine = relay.SEEN_BY_FIRST if self.from_second() else relay.SEEN_BY_SECOND
                found = players.get(mine, {})
            keys = ("xuid", "machineId", "hostAddress", "gamertag", "macAddress")
            self.reply(201, {k: found[k] for k in keys if k in found})
        else:
            log("    " + raw[:600].decode("utf-8", "replace"))
            if path.endswith("/sessions") and "sessionId" in data:
                remember_session(data)
            note_members(path, data)
            self.reply(201, {})

    def do_DELETE(self):
        path = self.path.strip("/")
        if self.refused(path):
            return
        log(f"API DELETE /{path}")
        self.read_body()
        # Round 54: nothing was deleted before and sessions/members of finished matches stayed
        # for ever. DELETE /title/<id>/sessions/<sessionId> forgets them.
        parts = path.split("/")
        if len(parts) >= 4 and parts[2] == "sessions":
            sid = parts[3]
            for key in {sid, sid.lower(), sid.upper()}:
                sessions.pop(key, None)
                session_members.pop(key, None)
        self.reply(200, {})

    def log_message(self, *args):
        pass


def tcp_client(conn, addr, port):
    log(f"TCP {port}: *** THE GAME CONNECTED from {addr[0]}:{addr[1]}")
    conn.settimeout(30)
    try:
        while True:
            data = conn.recv(4096)
            if not data:
                break
            log(f"TCP {port}: received {len(data)} bytes\n{dump(data)}")
            if data.startswith((b"GET ", b"POST ", b"PUT ", b"HEAD ")):
                # Web services we do not imitate yet: answer at once so the game
                # does not keep waiting. 5077 gets "empty"; the rest, "does not exist".
                status = "200 OK" if port == 5077 else "404 Not Found"
                conn.sendall(f"HTTP/1.1 {status}\r\nContent-Length: 0\r\n"
                             "Connection: close\r\n\r\n".encode())
                log(f"TCP {port}: peticion web {data.split(b' HTTP/')[0][:200]!r} -> {status}")
                break
    except OSError as e:
        log(f"TCP {port}: connection closed ({e})")
    finally:
        conn.close()


def tcp_listen(sock, port):
    while True:
        conn, addr = sock.accept()
        threading.Thread(target=tcp_client, args=(conn, addr, port), daemon=True).start()


def open_ports(kind, ports, target):
    opened = []
    for port in ports:
        sock = socket.socket(socket.AF_INET, kind)
        if not ON_WINDOWS:  # Linux: fast restart without waiting ~2 min for the port
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            sock.bind((BIND_IP, port))
            if kind == socket.SOCK_STREAM:
                sock.listen(8)
        except OSError:
            sock.close()
            continue
        threading.Thread(target=target, args=(sock, port), daemon=True).start()
        opened.append(port)
    return opened


def watch_connections():
    """Logs each new TCP connection of the emulator, even to a port we do not listen on."""
    seen = set()
    while True:
        try:
            tasks = subprocess.run(
                ["tasklist", "/FI", "IMAGENAME eq xenia_canary_netplay.exe", "/FO", "CSV", "/NH"],
                capture_output=True, text=True, errors="replace").stdout
            pids = set(re.findall(r'"xenia_canary_netplay\.exe","(\d+)"', tasks, re.I))
            if not pids:
                time.sleep(2)
                continue
            for _ in range(40):
                out = subprocess.run(["netstat", "-ano", "-p", "TCP"],
                                     capture_output=True, text=True, errors="replace").stdout
                for row in out.splitlines():
                    parts = row.split()
                    if len(parts) != 5 or parts[4] not in pids:
                        continue
                    remote = parts[2]
                    if remote.startswith(("0.0.0.0", "127.")):
                        continue
                    if remote not in seen:
                        seen.add(remote)
                        log(f"NETSTAT: the emulator is trying to connect to {remote} ({parts[3]})")
                time.sleep(0.1)
        except Exception as e:  # the watcher must not bring the server down
            log(f"NETSTAT: error {e}")
            time.sleep(5)


def udp_counters():
    """Reads the Windows UDP counters: received, no port, errors, sent."""
    out = subprocess.run(["netstat", "-s", "-p", "udp"], capture_output=True, text=True,
                         errors="replace").stdout
    numbers = [int(n) for n in re.findall(r"=\s*(\d+)", out)]
    return numbers[:4] if len(numbers) >= 4 else None


def watch_udp():
    """Diagnostics: notes how many UDP datagrams reach this PC (whether or not they reach the game)."""
    last = udp_counters()
    while True:
        time.sleep(1)
        try:
            now = udp_counters()
        except Exception as e:  # the watcher must not bring the server down
            log(f"UDP: error {e}")
            time.sleep(5)
            continue
        if now and last and now != last:
            d = [a - b for a, b in zip(now, last)]
            log(f"UDP on this PC: +{d[0]} received, +{d[1]} no port, +{d[2]} with errors, "
                f"+{d[3]} sent")
        last = now


def main():
    # On Windows, "reuse address" allows two servers at once: turn it off.
    # On Linux it is the opposite: without reuse, a quick restart cannot open the port.
    ThreadingHTTPServer.allow_reuse_address = not ON_WINDOWS
    # --red: the game on another PC at home can connect too
    api_host = "0.0.0.0" if ("--red" in sys.argv or arg_value("--ip")) else "127.0.0.1"
    try:
        api = ThreadingHTTPServer((api_host, HTTP_PORT), Api)
    except OSError as e:
        log(f"Could not open port {HTTP_PORT}: {e}. Is another server already running?")
        sys.exit(1)
    log("=" * 60)
    log(f"SERVER OPENJAM ready. This PC's IP: {MY_IP}")
    # over the internet only the ports the game uses
    tcp_ports = [8008, 8999, 9988, 10443, 17502] if "--accounts" in sys.argv else TCP_PORTS
    log(f"TCP listening: {open_ports(socket.SOCK_STREAM, tcp_ports, tcp_listen)}")
    if "--two-on-one-pc" in sys.argv:
        relay.start(log, MY_IP)
        second = ThreadingHTTPServer(("127.0.0.1", SECOND_HTTP_PORT), Api)
        threading.Thread(target=second.serve_forever, daemon=True).start()
    log("Keep this window open while you test the game.")
    if "--accounts" in sys.argv:
        accounts.start(log)
        accounts.online = blaze.connected_names
        blaze.ACCOUNTS = accounts
        accounts.on_paired = blaze.rematch
        accounts.rivals = blaze.game_rivals
        accounts.status_of = blaze.player_status
    blaze.ANNOUNCE = ip_for
    blaze.start(MY_IP, log, BIND_IP)
    if "--multi-tunnel" in sys.argv:  # server that does not play, several matches at once ("console" mode)
        # --tunnel-port: if someone also plays on the same machine, the game needs 3659 free;
        # the relay listens on another port and a network rule redirects what reaches 3659.
        blaze.start_tunnel_relay_multi(MY_IP, log, BIND_IP, int(arg_value("--tunnel-port") or 0))
    elif "--tunel-3659" in sys.argv:  # nobody plays on this PC
        blaze.start_tunnel_relay(MY_IP, log, BIND_IP)
    elif "--tunel-local" in sys.argv:  # someone also plays on this PC
        blaze.start_tunnel_relay(MY_IP, log, BIND_IP, local_game=True)
    if ON_WINDOWS:  # watchers using Windows tasklist/netstat (diagnostics)
        threading.Thread(target=watch_connections, daemon=True).start()
        threading.Thread(target=watch_udp, daemon=True).start()
    api.serve_forever()


if __name__ == "__main__":
    main()
