"""Relay for testing with TWO games on the SAME PC.

Both emulators have the same IP and each one sends "to the other" on its own port
(Xenia applies its port map to the destination too), so they cannot reach each other. Here:
  - game 1 uses port 3659 and game 2 is moved to 3660 (Xenia port map);
  - the relay listens on the real IP on both ports and catches what each game sends;
  - it delivers it to the other game by broadcast, which on Windows reaches the game and keeps
    the real IP and port 3659 as sender, which is what each game expects from the other.
  - also, each one gets a different MAC for the other: with the same one, Xenia thinks it is itself.

Only used for that test. With two different PCs it is not needed.
"""

import socket
import threading
import time

GAME_PORT = 3659
SECOND_PORT = 3660
BROADCAST = "255.255.255.255"

# internal names to keep each game's API data apart
SEEN_BY_FIRST = "juego-2"
SEEN_BY_SECOND = "juego-1"

active = False
second_players = set()  # XUIDs of those using the second emulator


def is_second(xuid):
    return xuid in second_players


def fake_mac(mac, viewer_is_second):
    """A MAC different from the real one: with the same one, Xenia thinks the other game is itself."""
    return mac[:5] + bytes([mac[5] ^ (2 if viewer_is_second else 1)])


def address_seen_by(viewer_xuid, owner_xuid, xddr):
    """XNADDR of 'owner' as it must be handed to 'viewer'.

    Format: local IP (4), public IP (4), port (2), MAC (6) and the rest. Only the MAC changes.
    """
    if not active or len(xddr) < 16 or is_second(viewer_xuid) == is_second(owner_xuid):
        return xddr
    return xddr[:10] + fake_mac(xddr[10:16], is_second(viewer_xuid)) + xddr[16:]


def _udp(ip, port):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((ip, port))
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    return sock


def start(log, lan_ip, game_port=GAME_PORT, second_port=SECOND_PORT):
    global active
    first = _udp(lan_ip, game_port)    # catches what game 1 sends; also delivers
    second = _udp(lan_ip, second_port)  # catches what game 2 sends
    echoes = []  # (when, data) delivered to game 1: Windows also sends them back to us
    lock = threading.Lock()

    def is_echo(data):
        with lock:
            limit = time.monotonic() - 1
            echoes[:] = [e for e in echoes if e[0] > limit]
            for i, (_, sent) in enumerate(echoes):
                if sent == data:
                    del echoes[i]
                    return True
        return False

    def forward(source, source_port, target_port, label, remember):
        count = 0
        while True:
            try:
                data, sender = source.recvfrom(65535)
                # only what that game sends; the rest are copies of our own deliveries
                if sender != (lan_ip, source_port):
                    continue
                if not remember and is_echo(data):
                    continue
                if remember:
                    with lock:
                        echoes.append((time.monotonic(), data))
                first.sendto(data, (BROADCAST, target_port))
            except OSError:
                continue  # Windows reports this when the destination has not opened its port yet
            count += 1
            if count <= 5 or count % 500 == 0:
                log(f"RELAY {label}: message {count}, {len(data)} bytes")

    for args in ((first, game_port, second_port, "game 1 -> game 2", False),
                 (second, second_port, game_port, "game 2 -> game 1", True)):
        threading.Thread(target=forward, args=args, daemon=True).start()
    active = True
    log(f"Relay ready on {lan_ip}: game 1 on port {game_port}, game 2 on {second_port}")
