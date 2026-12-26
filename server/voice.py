"""SERVER OPENJAM voice relay (UDP, port 3661). Does not touch game traffic.

Packet: b"OJV1", type, flags, sequence. Type 0 = "I want voice"; after the 8 bytes the account name may
follow (old clients do not send it). The answer is type 2: flag 1 if there is someone to talk to
and, after the 8 bytes, one "number<TAB>name" line for each. Type 1 = voice: forwarded to those
same players, with the speaker's number in byte 5."""
import socket
import threading
import time

PORT = 3661
MAGIC = b"OJV1"
ALIVE = 3.0          # seconds without a hello: gone
MAX_PER_SECOND = 80  # one voice is 50 packets per second
NAME_MAX = 32


class Peer:
    def __init__(self, now, slot):
        self.last = self.second = now
        self.count = 0
        self.slot = slot
        self.name = None     # account confirmed by the server
        self.mates = set()   # (ip, port) they hear and are heard by


def start(bind_ip, group_of, allowed, log, port=PORT, identify=None, together=None):
    """group_of(ip) -> IPs in that player's match, or None; allowed(ip) -> may use the relay.
    identify(ip, name) -> account name if it belongs to that IP, or None.
    together(ip_a, account_a, ip_b, account_b) -> those two hear each other (room or match, no block)."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((bind_ip, port))
    peers = {}  # (ip, port) -> Peer
    if together is None:
        def together(a_ip, _a, b_ip, _b):
            return b_ip in (group_of(a_ip) or ())

    def drop(address):
        peers.pop(address, None)
        for other in peers.values():
            other.mates.discard(address)

    def regroup(sender, peer, now):
        for address, other in peers.items():
            if address == sender:
                continue
            if now - other.last < ALIVE and together(sender[0], peer.name, address[0], other.name):
                peer.mates.add(address)
                other.mates.add(sender)
            else:
                peer.mates.discard(address)
                other.mates.discard(sender)

    def alive_mates(peer, now):
        return [(a, peers[a]) for a in peer.mates if a in peers and now - peers[a].last < ALIVE]

    def handle(data, sender):
        if not 8 <= len(data) <= 200 or data[:4] != MAGIC or not allowed(sender[0]):
            return
        now = time.monotonic()
        peer = peers.get(sender)
        if peer is None:
            for old in [a for a, p in peers.items() if now - p.last >= ALIVE]:
                drop(old)
            if len(peers) >= 200:
                return
            used = {p.slot for p in peers.values()}
            peer = peers[sender] = Peer(now, next(n for n in range(1, 256) if n not in used))
        if now - peer.second >= 1:
            peer.second, peer.count = now, 0
        peer.count += 1
        if peer.count > MAX_PER_SECOND:
            return
        kind = data[4]
        if kind == 0:
            peer.last = now
            claimed = data[8:8 + NAME_MAX].decode("ascii", "ignore").strip()
            peer.name = identify(sender[0], claimed) if identify and claimed else None
            if peer.name:  # same account on another port: that is its previous connection
                for old in [a for a, p in peers.items() if a != sender and p.name == peer.name]:
                    drop(old)
            regroup(sender, peer, now)
            found = sorted(alive_mates(peer, now), key=lambda m: m[1].slot)[:16]
            names = "".join(f"{p.slot}\t{p.name or ''}\n" for _, p in found)
            sock.sendto(MAGIC + bytes((2, 1 if found else 0, 0, 0)) + names.encode("ascii", "ignore"), sender)
        elif kind == 1:
            peer.last = now
            out = data[:5] + bytes((peer.slot,)) + data[6:]
            for address, _ in alive_mates(peer, now):
                sock.sendto(out, address)

    def run():
        while True:
            try:
                data, sender = sock.recvfrom(2048)
                handle(data, sender)
            except OSError:
                continue  # on Windows a closed destination shows up here as an error
            except Exception as error:  # voice must never bring the server down
                log(f"VOICE: error {error!r}")
                time.sleep(1)

    threading.Thread(target=run, daemon=True).start()
    log(f"VOICE: relay listening on {bind_ip}:{port} (UDP)")
    return sock
