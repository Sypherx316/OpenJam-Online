"""The minimum of EA Blaze 3.x for NBA JAM OFE: frames, TDF fields and responses.

Format reference: PocketRelay (open Blaze server for Mass Effect 3).
Trama: largo(2) componente(2) comando(2) error(2) tipo(1) opciones(1) secuencia(2) + campos TDF.
"""

import itertools
import socket
import struct
import threading
import time

import relay

import sys

# --trace-ip (round 37): each secondary service gets a different fake IP, to see in the game's
# memory which one ends up as the initial address of the match tunnel.
# The Blaze server (redirect) and /servers keep the real IP because without them there is no login.
TRACE_IP = "--trace-ip" in sys.argv
STEAM_VIRTUAL_IP = "--steam" in sys.argv  # relay = 127.77.0.1 (the port's Steam bridge)
FAKE = {"qos": "10.0.0.1", "tick": "10.0.0.2", "pss": "10.0.0.3", "tele": "10.0.0.4",
        "urls": "10.0.0.5"}


def addr_for(session, service):
    return FAKE[service] if TRACE_IP else session.my_ip


REDIRECTOR_PORT = 42124
BLAZE_PORT = 42128
QOS_PORT = 17502
SERVICE = "nbajam-2012-xbl2"

REQUEST, RESPONSE, NOTIFY = 0x00, 0x10, 0x20

NAMES = {
    (0x05, 0x01): "Redirector.getServerInstance",
    (0x8C9, 0x01): "OSDKSettings.fetchSettings",
    (0x8C9, 0x02): "OSDKSettings.fetchSettingsGroups",
    (0x07, 0x04): "Stats.getStatGroup",
    (0x01, 0x14): "Auth.updateAccount",
    (0x09, 0x0B): "Util.userSettingsSave",
    (0x09, 0x01): "Util.fetchClientConfig",
    (0x09, 0x02): "Util.ping",
    (0x09, 0x03): "Util.setClientData",
    (0x09, 0x07): "Util.preAuth",
    (0x09, 0x08): "Util.postAuth",
    (0x09, 0x0A): "Util.userSettingsLoad",
    (0x09, 0x0C): "Util.userSettingsLoadAll",
    (0x09, 0x16): "Util.setClientMetrics",
    (0x01, 0x1D): "Auth.listUserEntitlements2",
    (0x01, 0x1E): "Auth.getAccount",
    (0x0F, 0x02): "Messaging.fetchMessages",
    (0x09, 0x05): "Util.getTelemetryServer",
    (0x01, 0x32): "Auth.silentLogin",
    (0x01, 0x3C): "Auth.expressLogin",
    (0x01, 0x6E): "Auth.loginPersona",
    (0x01, 0x96): "Auth.xboxCreateAccount",
    (0x01, 0xAA): "Auth.xboxLogin",
    (0x04, 0x01): "GameManager.createGame",
    (0x04, 0x05): "GameManager.setPlayerCapacity",
    (0x04, 0x08): "GameManager.setPlayerAttributes",
    (0x04, 0x09): "GameManager.joinGame",
    (0x04, 0x0D): "GameManager.startMatchmaking",
    (0x04, 0x64): "GameManager.getGameListSnapshot",
    (0x04, 0x65): "GameManager.getGameListSubscription",
    (0x7802, 0x08): "UserSessions.updateHardwareFlags",
    (0x7802, 0x14): "UserSessions.updateNetworkInfo",
}


# ---------------------------------------------------------------- TDF: escribir

class Group(list):
    """List of (tag, value)."""


class UnionGroup(Group):
    """Union inside a list (HNET): option number and then its fields."""

    def __init__(self, key, fields):
        super().__init__(fields)
        self.key = key


class Map:
    def __init__(self, key_type, value_type, items):
        self.key_type, self.value_type, self.items = key_type, value_type, items


class List:
    def __init__(self, item_type, items):
        self.item_type, self.items = item_type, items


class Union:
    def __init__(self, key, field=None):
        self.key, self.field = key, field


T_INT, T_STR, T_BLOB, T_GROUP, T_LIST, T_MAP, T_UNION, T_INTLIST, T_PAIR, T_TRIPLE, T_FLOAT = range(11)


def varint(n):
    n = int(n)
    first = 0
    if n < 0:
        first, n = 0x40, -n
    first |= n & 0x3F
    n >>= 6
    out = bytearray([first | (0x80 if n else 0)])
    while n:
        byte = n & 0x7F
        n >>= 7
        out.append(byte | (0x80 if n else 0))
    return bytes(out)


def pack_tag(label):
    value = 0
    for i in range(4):
        c = label[i] if i < len(label) else " "
        value = (value << 6) | ((ord(c) - 0x20) & 0x3F)
    return value.to_bytes(3, "big")


class ObjectId(tuple):
    """(component, type, number): who a message goes to or comes from."""


def type_of(v):
    if isinstance(v, ObjectId):
        return T_TRIPLE
    if isinstance(v, Group):
        return T_GROUP
    if isinstance(v, Map):
        return T_MAP
    if isinstance(v, List):
        return T_LIST
    if isinstance(v, Union):
        return T_UNION
    if isinstance(v, str):
        return T_STR
    if isinstance(v, (bytes, bytearray)):
        return T_BLOB
    return T_INT


def encode_value(v):
    kind = type_of(v)
    if kind == T_INT:
        return varint(v)
    if kind == T_STR:
        raw = v.encode() + b"\0"
        return varint(len(raw)) + raw
    if kind == T_BLOB:
        return varint(len(v)) + bytes(v)
    if kind == T_TRIPLE:
        return b"".join(map(varint, v))
    if kind == T_GROUP:
        prefix = bytes([v.key]) if isinstance(v, UnionGroup) else b""
        return prefix + encode(v) + b"\0"
    if kind == T_LIST:
        return bytes([v.item_type]) + varint(len(v.items)) + b"".join(map(encode_value, v.items))
    if kind == T_MAP:
        body = b"".join(encode_value(k) + encode_value(x) for k, x in v.items.items())
        return bytes([v.key_type, v.value_type]) + varint(len(v.items)) + body
    if v.field is None:  # union vacia
        return bytes([0x7F])
    return bytes([v.key]) + encode([v.field])


def encode(fields):
    return b"".join(pack_tag(t) + bytes([type_of(v)]) + encode_value(v) for t, v in fields)


# ---------------------------------------------------------------- TDF: leer

class Reader:
    def __init__(self, data):
        self.data, self.pos = data, 0

    def byte(self):
        b = self.data[self.pos]
        self.pos += 1
        return b

    def take(self, n):
        if self.pos + n > len(self.data):
            raise IndexError("campo cortado")
        chunk = self.data[self.pos:self.pos + n]
        self.pos += n
        return chunk

    def varint(self):
        b = self.byte()
        negative = b & 0x40
        value, shift = b & 0x3F, 6
        while b & 0x80:
            b = self.byte()
            value |= (b & 0x7F) << shift
            shift += 7
        return -value if negative else value

    def field(self):
        raw = int.from_bytes(self.take(3), "big")
        label = "".join(
            chr(((raw >> s) & 0x3F) + 0x20) for s in (18, 12, 6, 0)).rstrip()
        return label, self.value(self.byte())

    def group(self):
        fields = {}
        if self.data[self.pos] == 0x02:  # optional mark at the start of some groups
            self.pos += 1
        while self.data[self.pos] != 0:
            k, v = self.field()
            fields[k] = v
        self.pos += 1
        return fields

    def list_group(self):
        """Group inside a list. If it is a union (HNET), it starts with the option number."""
        if self.data[self.pos] < 0x80 and self.data[self.pos + 1] >= 0x80:
            self.pos += 1
        return self.group()

    def value(self, kind):
        if kind == T_INT:
            return self.varint()
        if kind == T_STR:
            return self.take(self.varint()).rstrip(b"\0").decode("utf-8", "replace")
        if kind == T_BLOB:
            return self.take(self.varint())
        if kind == T_GROUP:
            return self.group()
        if kind == T_LIST:
            item = self.byte()
            count = self.varint()
            if item == T_GROUP:
                return [self.list_group() for _ in range(count)]
            return [self.value(item) for _ in range(count)]
        if kind == T_MAP:
            kt, vt = self.byte(), self.byte()
            result = {}
            for _ in range(self.varint()):
                k = self.value(kt)
                result[k] = self.value(vt)
            return result
        if kind == T_UNION:
            key = self.byte()
            if key == 0x7F:
                return ("union", key, None)
            return ("union", key, dict([self.field()]))
        if kind == T_INTLIST:
            return [self.varint() for _ in range(self.varint())]
        if kind == T_PAIR:
            return (self.varint(), self.varint())
        if kind == T_TRIPLE:
            return (self.varint(), self.varint(), self.varint())
        if kind == T_FLOAT:
            return struct.unpack(">f", self.take(4))[0]
        raise ValueError(f"tipo TDF desconocido {kind}")


def decode(data):
    reader, fields = Reader(data), {}
    try:
        while reader.pos < len(data):
            k, v = reader.field()
            fields[k] = v
    except (IndexError, ValueError, TypeError) as e:
        fields["(could not read the rest)"] = f"{e} at byte {reader.pos}"
    return fields


# ---------------------------------------------------------------- Respuestas

def frame(component, command, kind, seq, body, error=0):
    return struct.pack(">HHHHBBH", len(body) & 0xFFFF, component, command, error,
                       kind, 0, seq) + body


PLAYER_IDS = itertools.count(1000)  # each connection is a different player
STATE_LOCK = threading.RLock()      # players share rooms and matches


LOG = print
ACCOUNTS = None   # accounts module, with --accounts
ONLINE = set()    # Blaze sessions with an identified user
NAMED = set()     # the same ones, until their connection ends
ANNOUNCE = None   # function: player IP -> server IP to give them


def connected_names():
    return {s.name.lower() for s in list(ONLINE) if not s.closed}


def can_match(one, two):
    return ACCOUNTS is None or ACCOUNTS.can_match(one.name, two.name)


def note_addresses(target, data):
    """Diagnostics: notes which IP and MAC (XNADDR) go inside each notice or response."""
    found = []
    for i in range(8, len(data) - 6):
        if data[i + 8:i + 10] == b"\x8c\xa0" and data[i:i + 4] == data[i + 4:i + 8] and data[i] == 192:
            found.append(f"{socket.inet_ntoa(data[i:i + 4])} MAC {data[i + 10:i + 16].hex()}")
    if found:
        LOG(f"DIRECCIONES enviadas a [{target.player_id} {target.name}]: " + " | ".join(found))


class Session:
    def __init__(self, my_ip, conn=None):
        self.my_ip = my_ip
        self.conn = conn
        self.ip = None  # IP the player connected to Blaze from (to group the UDP relay)
        self.send_lock = threading.Lock()
        self.player_id = next(PLAYER_IDS)
        self.name = "Player"
        self.xuid = 0
        self.address = Union(0x7F)
        self.after_reply = []  # notices that go right after the response
        self.last_rx = time.monotonic()  # last time this game spoke (clients ping every ~15 s)
        self.closed = False              # the connection is already closed

    def send(self, data):
        with self.send_lock:
            self.conn.sendall(data)
        note_addresses(self, data)


def redirect(session, _request):
    ip = int.from_bytes(socket.inet_aton(session.my_ip), "big")
    return [
        ("ADDR", Union(0, ("VALU", Group([("IP", ip), ("PORT", BLAZE_PORT)])))),
        ("SECU", 0),
        ("XDNS", 0),
    ]


def pre_auth(session, _request):
    site = Group([("PSA", addr_for(session, "qos")), ("PSP", QOS_PORT), ("SNA", "local")])
    return [
        ("ANON", 0),
        ("ASRC", "303107"),
        ("CIDS", List(T_INT, [1, 25, 4, 28, 7, 9, 63490, 30720, 15, 30721, 30722,
                              30723, 30725, 30726, 2000])),
        ("CNGN", ""),
        ("CONF", Group([("CONF", Map(T_STR, T_STR, {
            "pingPeriod": "15s",
            "voipHeadsetUpdateRate": "1000",
            "xlspConnectionIdleTimeout": "300",
        }))])),
        ("INST", SERVICE),
        ("MINR", 0),
        ("NASP", "cem_ea_id"),
        ("PILD", ""),
        ("PLAT", "xbox360"),
        ("PTAG", ""),
        ("QOSS", Group([
            ("BWPS", site),
            ("LNP", 1),
            ("LTPS", Map(T_STR, T_GROUP, {"local": site})),
            ("SVID", 0x45410805),
        ])),
        ("RSRC", "303107"),
        ("SVER", "Blaze 3.9.4.1\n"),
    ]


def ping(_session, _request):
    return [("STIM", int(time.time()))]


def fetch_config(session, request):
    values = {}
    if request.get("CFID") == "OSDK_ROSTER":
        # Online roster data. The game's patch is always reported as up to date.
        values = {
            "ROSTER_CSUM": "",
            "ROSTER_URL": f"http://{addr_for(session, 'urls')}:8008/roster",
            "ROSTER_VER": "1",
        }
    elif request.get("CFID") == "OSDK_CUSTOM_DATA":
        for n in range(4):
            values[f"OSDK_CUSTOMDATAFILE_CRC_{n}"] = "1"
        for n in range(4):
            values[f"OSDK_CUSTOMDATAFILE_URL_{n}"] = f"http://{addr_for(session, 'urls')}:8008/custom{n}"
    return [("CONF", Map(T_STR, T_STR, values))]


def persona(session):
    return Group([
        ("DSNM", session.name), ("LAST", 0), ("PID", session.player_id),
        ("STAS", 0), ("XREF", session.xuid), ("XTYP", 1),
    ])


def login(session, request):
    session.name = request.get("GTAG") or session.name
    session.xuid = request.get("XUID") or session.xuid
    if ACCOUNTS is not None:  # the name is the account's, not whatever the game says
        name = ACCOUNTS.account_for(session.xuid, session.ip)
        if not name:
            raise ConnectionError("no account: username and password missing in the game")
        session.name = name
        ONLINE.add(session)
        NAMED.add(session)
    uid = session.player_id
    return [
        ("AGUP", 0),
        ("LDHT", ""),
        ("NTOS", 0),
        ("PCTK", "token-local"),
        ("PRIV", ""),
        ("SESS", Group([
            ("BUID", uid), ("FRST", 0), ("KEY", f"{uid:X}"), ("LLOG", 0),
            ("MAIL", "jugador@local"), ("PDTL", persona(session)), ("UID", uid),
        ])),
        ("SPAM", 0),
        ("THST", ""),
        ("TSUI", ""),
        ("TURI", ""),
    ]


def post_auth(session, _request):
    return [
        ("PSS", Group([
            ("ADRS", addr_for(session, "pss")), ("CSIG", b""), ("PJID", "303107"),
            # 10443 and not 443: Android (Termux) cannot open ports below 1024
            ("PORT", 10443), ("RPRT", 15), ("TIID", 0),
        ])),
        ("TELE", Group([
            ("ADRS", addr_for(session, "tele")), ("ANON", 0), ("DISA", ""), ("FILT", ""),
            ("LOC", 0x656E5553), ("NOOK", ""), ("PORT", 9988), ("SDLY", 15000),
            ("SESS", "local"), ("SKEY", "local"), ("SPCT", 0), ("STIM", ""),
        ])),
        ("TICK", Group([("ADRS", addr_for(session, "tick")), ("PORT", 8999), ("SKEY", "local")])),
        ("UROP", Group([("TMOP", 1), ("UID", session.player_id)])),
    ]


def settings_load_all(_session, _request):
    return [("SMAP", Map(T_STR, T_STR, {}))]


def settings_load(_session, request):
    """With an empty response the game thinks it is the first time and shows EA's "Welcome back" and
    "Information Sharing" every time. "0" is what the game itself saves after showing them."""
    if request.get("KEY") == "FirstTimeFlag":
        return [("DATA", "0"), ("KEY", "FirstTimeFlag")]
    return []


def fetch_messages(_session, _request):
    return [("MCNT", 0)]


# Settings EA used to send. If missing, the game hangs looking for them (Arena Challenges).
ARENA_SETTINGS = {
    "O_BRONZE_THRES": 1, "O_SILVER_THRES": 5, "O_GOLD_THRES": 10,
    "O_PLATINUM_THRES": 20, "O_DIAMOND_THRES": 40,
    "O_BRONZE_RWD": 1, "O_SILVER_RWD": 2, "O_GOLD_RWD": 3,
    "O_PLATINUM_RWD": 4, "O_DIAMOND_RWD": 5,
    "weeklyDay": 1, "weeklyHour": 12,
}


def fetch_settings(_session, _request):
    """OSDKSettings.fetchSettings: list of numeric settings (ID and default value)."""
    return [("LSIN", List(T_GROUP, [Group([("DEF", value), ("ID", name)])
                                    for name, value in ARENA_SETTINGS.items()]))]


def update_network(session, request):
    """Stores the address the game announces; it is returned to it in a notice."""
    address = request.get("ADDR")
    if address and address[2]:
        value = address[2].get("VALU", {})
        if "XDDR" in value:
            session.address = Union(address[1], ("VALU", Group(
                [("XDDR", value["XDDR"]), ("XUID", value.get("XUID", session.xuid))])))
    return []


def network_notification(session):
    data = Group([
        ("ADDR", session.address),
        ("BPS", "local"),
        ("CTY", ""),
        ("HWFG", 0),
        ("QDAT", Group([("DBPS", 0), ("NATT", 0), ("UBPS", 0)])),
        ("UATT", 0),
    ])
    return frame(0x7802, 0x01, NOTIFY, 0, encode([("DATA", data), ("USID", session.player_id)]))


HANDLERS = {
    (0x05, 0x01): redirect,
    (0x8C9, 0x01): fetch_settings,
    (0x09, 0x0A): settings_load,
    (0x09, 0x0C): settings_load_all,
    (0x0F, 0x02): fetch_messages,
    (0x7802, 0x14): update_network,
    (0x09, 0x01): fetch_config,
    (0x09, 0x02): ping,
    (0x09, 0x07): pre_auth,
    (0x09, 0x08): post_auth,
    (0x01, 0x32): login,
    (0x01, 0x3C): login,
    (0x01, 0xAA): login,
}
LOGINS = {(0x01, 0x32), (0x01, 0x3C), (0x01, 0xAA)}


# ---------------------------------------------------------------- Salas (Playgroups, 0x06)
# Formats taken from the game's code (PlaygroupInfo, PlaygroupMemberInfo,
# JoinPlaygroupResponse and NotifyJoinPlaygroup).

PLAYGROUP_IDS = itertools.count(1)
PLAYGROUPS = {}  # room number -> Playgroup


class Playgroup:
    def __init__(self, pgid, owner, info, member):
        self.id, self.owner, self.info = pgid, owner, info  # info: dict etiqueta -> valor
        self.members = [(owner, member)]                    # (player, dict tag -> value)


def to_union(value):
    """Turns a parsed union ('union', key, {tag: group}) so it can be written again."""
    if not value or not value[2]:
        return Union(0x7F)
    inner = value[2].get("VALU", {})
    return Union(value[1], ("VALU", Group([("XDDR", inner.get("XDDR", b"")),
                                           ("XUID", inner.get("XUID", 0))])))


def playgroup_member(session, address, slot):
    return {
        "ATTR": Map(T_STR, T_STR, {}),
        "JTIM": int(time.time()),
        "PERM": 0xFFFF,
        "PNET": address,
        "SID": slot,
        "USER": Group([
            ("AID", session.player_id), ("ALOC", 0x656E5553), ("EXBB", b""),
            ("EXID", session.xuid), ("ID", session.player_id), ("NAME", session.name),
        ]),
    }


def address_for(address, owner, viewer):
    """Address of 'owner' stored in a room, as delivered to 'viewer' (relay)."""
    if viewer is owner or not address.field:
        return address
    fields = dict(address.field[1])
    xddr = relay.address_seen_by(viewer.xuid, owner.xuid, fields["XDDR"])
    return Union(address.key, ("VALU", Group([("XDDR", xddr), ("XUID", fields["XUID"])])))


def member_data(member, owner, viewer):
    return Group(dict(member, PNET=address_for(member["PNET"], owner, viewer)).items())


def group_info(group, viewer):
    return Group(dict(group.info, HNET=address_for(group.info["HNET"], group.owner, viewer)).items())


def join_notice(group, viewer):
    """NotifyJoinPlaygroup: the whole room, for whoever just joined."""
    return frame(0x06, 0x33, NOTIFY, 0, encode([
        ("INFO", group_info(group, viewer)),
        ("MLST", List(T_GROUP, [member_data(m, who, viewer) for who, m in group.members])),
        ("USER", viewer.player_id)]))


def create_playgroup(session, request):
    leave_playgroups(session, session)
    asked = request.get("PGRP", {})
    host = to_union(asked.get("HNET"))
    playgroup_id = next(PLAYGROUP_IDS)
    info = {
        "ATTR": Map(T_STR, T_STR, asked.get("ATTR", {})),
        "ENBV": asked.get("ENBV", 1),
        "HNET": host,
        "HSID": 0,
        "JOIN": asked.get("JOIN", 0),
        "MLIM": asked.get("MLIM", 4),
        "NAME": asked.get("NAME") or session.name,
        "NTOP": asked.get("NTOP", 130),
        "OWNR": session.player_id,
        "PGID": playgroup_id,
        "PRES": asked.get("PRES", 0),
        "UKEY": asked.get("UKEY", ""),
        "UPRS": asked.get("UPRS", 0),
        "UUID": f"sala-local-{playgroup_id}",
        "VOIP": asked.get("VOIP", 2),
        "XNNC": asked.get("XNNC", b""),
        "XSES": asked.get("XSES", b""),
    }
    group = PLAYGROUPS[playgroup_id] = Playgroup(playgroup_id, session, info,
                                                 playgroup_member(session, host, 0))
    session.after_reply.append(join_notice(group, session))
    return [("INFO", Group(info.items()))]


def finalize_playgroup(session, request):
    """The host delivers its Xbox session data: those who join later need it."""
    group = PLAYGROUPS.get(request.get("PGID"))
    if group and group.owner is session:
        group.info["XNNC"] = request.get("XNNC", b"")
        group.info["XSES"] = request.get("XSES", b"")
    return []


def join_playgroup(session, request):
    """joinPlaygroup: the Arena guest joins the host's room. The game asks for it with PGID 0 and the
    host's name in USER. The response carries INFO, like createPlaygroup's (the game uses the same
    routine for both, sub_82690500): with it the room is created, and then the member list arrives in
    NotifyJoinPlaygroup. With an empty response it discarded the notice."""
    wanted = request.get("PGID")
    name = ((request.get("USER") or {}).get("NAME") or "").lower()
    group = next((g for g in sorted(PLAYGROUPS.values(), key=lambda g: g.id, reverse=True)
                  if g.owner is not session and not g.owner.closed
                  and (g.id == wanted if wanted else g.owner.name.lower() == name)), None)
    if group is None:
        LOG(f"ROOM: [{session.player_id} {session.name}] asks to join and there is no room of '{name}'")
        return []
    if not may_enter(group.owner, session):
        LOG(f"ROOM: {session.name} cannot join {group.owner.name}'s room")
        return []
    if any(who is session for who, _ in group.members):
        session.after_reply.append(join_notice(group, session))
        return [("INFO", group_info(group, session))]
    if len(group.members) >= group.info["MLIM"]:
        LOG(f"ROOM: {group.owner.name}'s room is full")
        return []
    leave_playgroups(session, session)
    used = {m["SID"] for _, m in group.members}
    slot = next(n for n in range(len(used) + 1) if n not in used)
    member = playgroup_member(session, to_union(request.get("PNET")), slot)
    others = [who for who, _ in group.members]
    group.members.append((session, member))
    for other in others:  # so each one knows who the other is
        session.send(login_notifications(other, session))
        push(other, session, login_notifications(session, other))
        push(other, session, frame(0x06, 0x34, NOTIFY, 0, encode([
            ("MEMB", member_data(member, session, other)), ("PGID", group.id)])))
    session.after_reply.append(join_notice(group, session))  # after the response
    LOG(f"ROOM: {session.name} joins {group.owner.name}'s room (room {group.id})")
    return [("INFO", group_info(group, session))]


def drop_member(group, session, sender):
    """Removes a member. If it was the owner, the room closes for the others."""
    others = [who for who, _ in group.members if who is not session]
    group.members = [(who, m) for who, m in group.members if who is not session]
    if session is group.owner or not group.members:
        PLAYGROUPS.pop(group.id, None)
        if ACCOUNTS is not None and session is group.owner:
            ACCOUNTS.room_closed(session.name)
        for other in others:  # NotifyDestroyPlaygroup, REAS 0
            push(other, sender, frame(0x06, 0x32, NOTIFY, 0, encode([("PGID", group.id), ("REAS", 0)])))
        return
    for other in others:  # NotifyMemberRemovedFromPlaygroup: MLST is the number of the one leaving
        push(other, sender, frame(0x06, 0x35, NOTIFY, 0, encode([
            ("MLST", session.player_id), ("PGID", group.id), ("REAS", 0)])))


def leave_playgroups(session, sender):
    for group in list(PLAYGROUPS.values()):
        if any(who is session for who, _ in group.members):
            drop_member(group, session, sender)


def leave_playgroup(session, request):
    group = PLAYGROUPS.get(request.get("PGID"))
    if group and any(who is session for who, _ in group.members):
        drop_member(group, session, session)
        session.after_reply.append(frame(0x06, 0x35, NOTIFY, 0, encode([
            ("MLST", session.player_id), ("PGID", group.id), ("REAS", 0)])))
    return []


def address_seen_by(owner, viewer):
    """Address of 'owner' as delivered to 'viewer' (only changes with the relay)."""
    if viewer is None or not owner.address.field:
        return owner.address
    fields = dict(owner.address.field[1])
    xddr = relay.address_seen_by(viewer.xuid, owner.xuid, fields["XDDR"])
    return Union(owner.address.key, ("VALU", Group([("XDDR", xddr), ("XUID", fields["XUID"])])))


def login_notifications(session, viewer=None):
    """Notices about a user: to themselves on sign-in, or to another player in their match."""
    data = Group([
        ("ADDR", address_seen_by(session, viewer)),
        ("BPS", "local"),
        ("CTY", ""),
        ("HWFG", 0),
        ("QDAT", Group([("DBPS", 0), ("NATT", 4), ("UBPS", 0)])),
        ("UATT", 0),
    ])
    user = Group([
        ("AID", session.player_id), ("ALOC", 0x656E5553), ("EXID", session.xuid),
        ("ID", session.player_id), ("NAME", session.name),
    ])
    return (
        frame(0x7802, 0x02, NOTIFY, 0, encode([("DATA", data), ("USER", user)]))
        + frame(0x7802, 0x05, NOTIFY, 0, encode([("FLGS", 3), ("ID", session.player_id)]))
    )


HANDLERS[(0x06, 0x01)] = create_playgroup


def destroy_playgroup(session, request):
    # Round 67: as with matchmaking, the game expects the close to be confirmed
    # (NotifyDestroyPlaygroup 0x32, REAS 0 = normal close); before it only got the empty response.
    group = PLAYGROUPS.get(request.get("PGID"))
    if group and any(who is session for who, _ in group.members):
        drop_member(group, session, session)
    session.after_reply.append(frame(0x06, 0x32, NOTIFY, 0, encode([
        ("PGID", request.get("PGID", 0)), ("REAS", 0)])))
    return []


HANDLERS.update({
    (0x06, 0x02): destroy_playgroup,
    (0x06, 0x03): join_playgroup,
    (0x06, 0x04): leave_playgroup,
    (0x06, 0x09): finalize_playgroup,
})
NAMES.update({(0x06, n): "Playgroups." + name for n, name in enumerate(
    ["createPlaygroup", "destroyPlaygroup", "joinPlaygroup", "leavePlaygroup",
     "setPlaygroupAttributes", "setMemberAttributes", "kickPlaygroupMember",
     "setPlaygroupJoinControls", "finalizePlaygroupCreation", "lookupPlaygroupInfo",
     "resetPlaygroupSession"], start=1)})


# ---------------------------------------------------------------- Group messages (Messaging, 0x0F)
# The game seats the guest (2nd pad) by sending "G|1" to its group and expecting to get it back.
# A message to a room (TARG 6,1,number) goes to all its members; anything else returns to the sender.

MESSAGE_IDS = itertools.count(1)


def send_message(session, request):
    # The room selector: MODE_TOGGLE_INDEX 0 = Road Trip (together), 1 = Online Arena (rivals)
    text = str(request.get("ATTR", {}).get(65282, ""))
    if ACCOUNTS is not None and text.startswith("M|MODE_TOGGLE_INDEX|"):
        ACCOUNTS.lobby_mode(session.name, text.rsplit("|", 1)[1])
    message_id = next(MESSAGE_IDS)
    payload = Group([
        ("ATTR", Map(T_INT, T_STR, request.get("ATTR", {}))),
        ("FLAG", request.get("FLAG", 0)),
        ("STAT", request.get("STAT", 0)),
        ("TAG", request.get("TAG", 0)),
        ("TARG", ObjectId(request.get("TARG", (0, 0, 0)))),
        ("TYPE", request.get("TYPE", 0)),
    ])
    message = frame(0x0F, 0x01, NOTIFY, 0, encode([
        ("FLAG", request.get("FLAG", 0)),
        ("MGID", message_id),
        ("NAME", session.name),
        ("PYLD", payload),
        ("SRCE", ObjectId((0x7802, 1, session.player_id))),
        ("TIME", int(time.time())),
    ]))
    target = tuple(request.get("TARG", (0, 0, 0)))
    group = PLAYGROUPS.get(target[2]) if target[:2] == (6, 1) else None
    members = [who for who, _ in group.members] if group else []
    for other in members if session in members else [session]:
        push(other, session, message)
    return [("MGID", message_id), ("MIDS", List(T_INT, [message_id]))]


HANDLERS[(0x0F, 0x01)] = send_message
NAMES[(0x0F, 0x01)] = "Messaging.sendMessage"


# ---------------------------------------------------------------- Match (GameManager, 0x04)
# Command and notice numbers, and formats, taken from the game's code.

GAME_IDS = itertools.count(1)
GAMES = {}      # match number -> Game
SEARCHING = []  # (player, request, search number) waiting for an opponent
SEARCH_IDS = itertools.count(1)
GAME_INITIALIZING, PLAYER_CONNECTING, PLAYER_CONNECTED = 1, 2, 4
HOST_LEAVE_GRACE_S = 0    # round 55; 0 = previous behaviour (tell the guest at once)
STALE_SEARCH_S = 90   # a searcher silent for this long is no longer matched as host
IDLE_CONN_S = 150     # Blaze connection with no message (not even ping) for this long: considered dead

# Relay mode, like the Skate 3 Blaze server (same BlazeSDK era): the announced "host"
# is a UDP relay on this server and each player has no address of their own,
# so the games do not connect directly to each other but through the relay, which forwards.
# Rounds 24-25: with this mode the game keeps waiting (XNetConnect to the server but sends
# nothing) and the team screen freezes. Off: back to the earlier mode, where both games
# send their traffic (ProtoTunnel, UDP 3659) to the server IP.
RELAY = False
RELAY_BASE_PORT = 17000
NTOP_DIRTYCAST_FAILOVER = 132
# Round 25: with IpAddress (like Skate 3) the game did not try to connect. Formats taken from the
# ejecutable: XboxServerAddress = PORT(u16), SITE(str), SVID(u32).
RELAY_AS_XBOX_SERVER = True
XLSP_SERVICE_ID = 0x45410805


class GameRelay:
    """UDP relay for one match: what one player sends is forwarded to the others."""

    def __init__(self, game_id, my_ip):
        self.port = RELAY_BASE_PORT + game_id
        self.game_id = game_id
        self.peers = []     # (ip, port) of each game, in order of appearance
        self.count = 0
        self.closed = False
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("0.0.0.0", self.port))
        self.sock.settimeout(1.0)
        threading.Thread(target=self.run, daemon=True).start()
        LOG(f"RELAY match {game_id}: listening on {my_ip}:{self.port} (UDP)")

    def run(self):
        last = time.monotonic()
        while not self.closed:
            try:
                data, sender = self.sock.recvfrom(65535)
            except socket.timeout:
                continue
            except OSError:
                continue  # Windows reports this if a destination has not opened its port yet
            if sender not in self.peers:
                self.peers.append(sender)
                LOG(f"RELAY match {self.game_id}: new game {sender[0]}:{sender[1]}"
                    f" ({len(self.peers)} so far)")
            self.count += 1
            if self.count <= 12:
                LOG(f"RELAY match {self.game_id}: {sender[0]}:{sender[1]} sends "
                    f"{len(data)} bytes: {data[:40].hex()}")
            for peer in self.peers:
                if peer != sender:
                    try:
                        self.sock.sendto(data, peer)
                    except OSError:
                        pass
            if time.monotonic() - last > 5:
                last = time.monotonic()
                LOG(f"RELAY match {self.game_id}: {self.count} packets, "
                    f"juegos: {', '.join(f'{p[0]}:{p[1]}' for p in self.peers)}")

    def close(self):
        self.closed = True
        try:
            self.sock.close()
        except OSError:
            pass


class Game:
    def __init__(self, host, request):
        self.id = next(GAME_IDS)
        self.host = host
        self.request = request
        self.slots = request.get("PMAX") or 2
        self.players = [host]
        self.pulled = set()      # brought in by the room (createGame with BTPL), not by their own request
        self.player_attrs = {}   # per-player attributes (the 2nd pad guest goes there)
        self.connected = set()
        self.state = GAME_INITIALIZING
        self.nonce = b""    # XNNC and XSES: the Xbox session the host creates
        self.session = b""
        self.waiting = []   # (player, search number, request) joining once there is a session
        self.matchmade = False  # born from startMatchmaking (not createGame)
        self.relay = GameRelay(self.id, host.my_ip) if RELAY else None
        GAMES[self.id] = self


def close_game(game, sender=None):
    GAMES.pop(game.id, None)
    if game.relay:
        game.relay.close()
        LOG(f"RELAY match {game.id}: closed")
    # Round 66: matched players waiting for the host to create the match keep searching.
    # Before they were dropped and their game kept searching for ever.
    waiting, game.waiting = game.waiting, []
    for player, search_id, request in waiting:
        if not player.closed and search_id is not None:   # None = was waiting to join an Arena: no search
            place(player, request, search_id, sender)


def push(target, sender, data):
    """Notice for a player: if it is the requester, it goes out after their response."""
    if target is sender:
        target.after_reply.append(data)
        return
    try:
        target.send(data)
    except OSError:
        pass  # that player is already gone


def game_notice(target, sender, command, fields):
    push(target, sender, frame(0x04, command, NOTIFY, 0, encode(fields)))


def broadcast(game, sender, command, fields):
    for player in game.players:
        game_notice(player, sender, command, fields)


def host_addresses(game, viewer):
    """Host addresses: they come in HNET (create) or PNET (search)."""
    if game.relay:  # the host each game sees is the relay
        if RELAY_AS_XBOX_SERVER:
            # XboxServerAddress (option 1): on Xbox, servers are reached through XLSP
            # (XNetServerToInAddr, which in Xenia gives the /servers IP, i.e. this server)
            return [UnionGroup(1, [("PORT", game.relay.port), ("SITE", "local"),
                                   ("SVID", XLSP_SERVICE_ID)])]
        ip = int.from_bytes(socket.inet_aton("127.77.0.1" if STEAM_VIRTUAL_IP else game.host.my_ip), "big")
        return [UnionGroup(3, [("IP", ip), ("PORT", game.relay.port)])]  # IpAddress
    request = game.request
    found = request.get("HNET")
    if not found:
        own = request.get("PNET")
        found = [own[2]["VALU"]] if own and own[2] else []
    return [UnionGroup(0, [
        ("XDDR", relay.address_seen_by(viewer.xuid, game.host.xuid, h.get("XDDR", b""))),
        ("XUID", h.get("XUID", 0))]) for h in found]


def game_data(game, viewer):
    request, pid = game.request, game.host.player_id
    host = Group([("HPID", pid), ("HSLT", 0)])
    return Group([
        ("ADMN", List(T_INT, [pid])),
        ("ATTR", Map(T_STR, T_STR, request.get("ATTR", {}))),
        ("CAP", List(T_INT, request.get("PCAP", [0, game.slots]))),
        ("CRIT", Map(T_STR, T_STR, request.get("CRIT", {}))),
        ("GID", game.id),
        ("GNAM", request.get("GNAM") or game.host.name),
        ("GPVH", 1),
        ("GSET", request.get("GSET", 0)),
        ("GSID", game.id),
        ("GSTA", game.state),
        ("GTYP", request.get("GTYP", "")),
        ("HNET", List(T_GROUP, host_addresses(game, viewer))),
        ("HSES", pid),
        ("IGNO", request.get("IGNO", 0)),
        ("MCAP", game.slots),
        ("NQOS", Group([("DBPS", 0), ("NATT", 0 if game.relay else 4), ("UBPS", 0)])),
        ("NRES", request.get("NRES", 0)),
        ("NTOP", NTOP_DIRTYCAST_FAILOVER if game.relay else request.get("NTOP", 130)),
        ("PGID", request.get("PGID", "")),
        ("PGSR", b""),
        ("PHST", host),
        ("PRES", request.get("PRES", 1)),
        ("PSAS", "local"),
        ("QCAP", request.get("QCAP", 0)),
        ("SEED", 12345 + game.id),
        ("TCAP", request.get("TCAP", 0)),
        ("THST", host),
        ("TIDS", List(T_INT, [])),
        ("UUID", f"partida-local-{game.id}"),
        ("VOIP", request.get("VOIP", 2)),
        ("VSTR", request.get("VSTR") or request.get("GVER", "")),
        ("XNNC", game.nonce),
        ("XSES", game.session),
    ])


def player_data(game, player, viewer):
    # Slot type (0 public, 1 private). The group match is created with capacity [0, 2]: without SLOT the
    # game places the host in a public one and then rejects the guest (2nd pad).
    public = game.request.get("PCAP", [0, game.slots])[0]
    return Group([
        ("BLOB", b""),
        ("EXID", player.xuid),
        ("GID", game.id),
        ("LOC", 0x656E5553),
        ("NAME", player.name),
        ("PATT", Map(T_STR, T_STR, game.player_attrs.get(player.player_id, {}))),
        ("PID", player.player_id),
        # with a relay, no address of their own: this way the game connects to the relay
        ("PNET", Union(0x7F) if game.relay else address_seen_by(player, viewer)),
        ("SID", game.players.index(player)),
        ("SLOT", 0 if public else 1),
        ("STAT", PLAYER_CONNECTED if player.player_id in game.connected else PLAYER_CONNECTING),
        ("TIDX", 0xFFFF),
        ("TIME", int(time.time() * 1000000)),
        ("UID", player.player_id),
    ])


def send_setup(game, target, sender, search_id=None, context=0):
    """NotifyGameSetup. REAS says whether the player created the match (DCTX 0), joined it (1) or came searching."""
    if target in game.pulled:   # IndirectJoinGameSetupContext: their room brings them in
        reason = Union(2, ("VALU", Group([("RPVC", 0)])))
    elif search_id is None:
        reason = Union(0, ("VALU", Group([("DCTX", context)])))
    else:
        reason = Union(3, ("VALU", Group([
            ("FIT", 100), ("MAXF", 100), ("MSID", search_id), ("USID", target.player_id)])))
    game_notice(target, sender, 0x14, [
        ("GAME", game_data(game, target)),
        ("PROS", List(T_GROUP, [player_data(game, p, target) for p in game.players])),
        ("REAS", reason),
    ])


def add_player(game, player, sender, search_id):
    for other in game.players:  # so each one knows who the other is
        push(player, sender, login_notifications(other, player))
        push(other, sender, login_notifications(player, other))
    if ACCOUNTS is not None and game.matchmade:
        for other in game.players:
            ACCOUNTS.played(player.name, other.name)
    game.players.append(player)
    for other in game.players[:-1]:
        game_notice(other, sender, 0x15, [("GID", game.id),
                                          ("PDAT", player_data(game, player, other))])
    send_setup(game, player, sender, search_id, context=1)   # no search (search_id None): came via joinGame


def may_enter(host, guest):
    """Arena invitation: only between friends or members of the same room, and with no block."""
    if ACCOUNTS is None:
        return True
    one, two = host.name.lower(), guest.name.lower()
    return (ACCOUNTS.same_edition(one, two) and not ACCOUNTS.blocked(one, two)
            and (two in ACCOUNTS.friends_of(one) or ACCOUNTS.same_room(one, two)))


def join_game(session, request):
    """joinGame: accepted Arena invitation (JMET 4). The guest's game asks to join the match of the
    user who invited them (USER.EXID = their XUID). Only createGame arenas, friends or same room."""
    host_xuid = (request.get("USER") or {}).get("EXID")
    wanted = request.get("GID")
    game = next((g for g in sorted(GAMES.values(), key=lambda g: g.id, reverse=True)
                 if not g.matchmade and g.host is not session and not g.host.closed
                 and (g.id == wanted if wanted else host_xuid and g.host.xuid == host_xuid)), None)
    if game is None:
        LOG(f"ARENA: [{session.player_id} {session.name}] asks to join and the host has no room")
        return []
    if session in game.players:
        return [("GID", game.id)]
    if not may_enter(game.host, session):
        LOG(f"ARENA: {session.name} cannot join {game.host.name}'s room")
        return []
    if len(game.players) + len(game.waiting) >= game.slots:
        LOG(f"ARENA: {game.host.name}'s room is full")
        return []
    leave_all(session, session)
    if not game.session:    # the host has not created the Xbox session yet: joins when done (finalize_game)
        game.waiting.append((session, None, request))
    else:
        add_player(game, session, session, None)
    LOG(f"ARENA: {session.name} joins {game.host.name}'s room (match {game.id})")
    return [("GID", game.id)]


def create_game(session, request):
    leave_all(session, session)
    game = Game(session, request)
    send_setup(game, session, session)
    pull_group(game, session, request)
    return [("GID", game.id)]


def pull_group(game, host, request):
    """createGame with the room in BTPL (Road Trip match): the server brings in the other members. They join
    when the host delivers its Xbox session (finalize_game)."""
    template = request.get("BTPL")
    group = PLAYGROUPS.get(template[2]) if template and tuple(template[:2]) == (6, 1) else None
    if group is None or group.owner is not host:
        return
    for member, _ in list(group.members):
        if member is host or member.closed or len(game.players) + len(game.waiting) >= game.slots:
            continue
        if ACCOUNTS is not None and not ACCOUNTS.same_edition(host.name, member.name):
            LOG(f"ROOM: {member.name} stays in the room: has a different edition from {host.name}")
            continue
        leave_all(member, host)
        game.pulled.add(member)
        game.waiting.append((member, None, request))
        LOG(f"ROOM: {member.name} moves to {host.name}'s match (match {game.id})")


def request_from_search(search):
    """Match data from a search (when it has to be created)."""
    criteria = search.get("CRIT", {})
    attributes = {rule["NAME"]: rule["VALU"][0]
                  for rule in criteria.get("RLST", []) if rule.get("VALU")}
    slots = criteria.get("SIZE", {}).get("PCNT") or 2
    return {
        "ATTR": attributes, "CRIT": search.get("ECRI", {}), "GSET": search.get("GSET", 0),
        "GTYP": "gameType" + attributes.get("OSDK_gameMode", "0"),
        "IGNO": search.get("IGNO", 0), "NTOP": search.get("NTOP", 130), "PCAP": [slots, 0],
        "PMAX": slots, "PNET": search.get("PNET"), "VOIP": search.get("VOIP", 2),
        "GVER": search.get("GVER", ""),
    }


def start_matchmaking(session, request):
    """If there is a match with a free slot, join it. If another player is searching, make one with both."""
    leave_all(session, session)
    search_id = next(SEARCH_IDS)
    # Round 52: a searcher that no longer talks (closed, or > STALE_SEARCH_S without even a ping) cannot
    # be host: the newcomer would be waiting for a ghost.
    now = time.monotonic()
    for entry in list(SEARCHING):
        if entry[0].closed or now - entry[0].last_rx > STALE_SEARCH_S:
            SEARCHING.remove(entry)
            LOG(f"BUSQUEDA: descarto a [{entry[0].player_id} {entry[0].name}] "
                f"(closed={entry[0].closed}, silent {now - entry[0].last_rx:.0f} s)")
    place(session, request, search_id, session)
    return [("MSID", search_id)]


def place(session, request, search_id, sender):
    """Places the searcher: in a match with a free slot, with another searcher, or waiting."""
    for game in GAMES.values():
        # only matches born from a search: createGame ones are each player's arena,
        # which the game closes when it starts searching (round 27: merging there broke everything)
        if (game.matchmade and len(game.players) + len(game.waiting) < game.slots
                and can_match(game.host, session)):
            if game.session:
                add_player(game, session, sender, search_id)
            else:  # Round 66: the host has not created it yet; before, a repeat searcher was left apart
                game.waiting.append((session, search_id, request))
            return
    rival = next((i for i, entry in enumerate(SEARCHING) if can_match(entry[0], session)), None)
    if rival is not None:
        host, host_search, host_search_id = SEARCHING.pop(rival)
        game = Game(host, request_from_search(host_search))
        game.matchmade = True
        game.waiting.append((session, search_id, request))
        send_setup(game, host, sender, host_search_id)
    else:
        SEARCHING.append((session, request, search_id))


def rematch():
    """Two friends who were already searching before one accepted: join them now. Without this they
    waited for ever, because matching only happens when a new search arrives."""
    if ACCOUNTS is None:
        return
    with STATE_LOCK:
        for i, (host, host_search, host_search_id) in enumerate(SEARCHING):
            for j in range(i + 1, len(SEARCHING)):
                guest, request, search_id = SEARCHING[j]
                mate = ACCOUNTS.partner(host.name.lower())
                if mate != guest.name.lower() or ACCOUNTS.partner(mate) != host.name.lower():
                    continue
                if host.closed or guest.closed:
                    continue
                del SEARCHING[j], SEARCHING[i]
                game = Game(host, request_from_search(host_search))
                game.matchmade = True
                game.waiting.append((guest, search_id, request))
                LOG(f"BUSQUEDA: junto a {host.name} y {guest.name} (aceptaron mientras buscaban)")
                send_setup(game, host, None, host_search_id)
                return


def cancel_matchmaking(session, request):
    SEARCHING[:] = [entry for entry in SEARCHING if entry[0] is not session]
    # Round 53: if already matched as guest (waiting for the host to create the session), they must
    # also be removed from that list; before, finalizeGameCreation forced them into a match
    # they had already given up (seen 10:12:59 -> 10:13:01).
    for game in list(GAMES.values()):
        game.waiting = [entry for entry in game.waiting if entry[0] is not session]
        # Round 66: matched as host and still alone: cancelling undoes that match
        if game.matchmade and game.players == [session]:
            close_game(game, session)
    if ACCOUNTS is not None:  # whoever stops searching withdraws their unanswered invitation
        ACCOUNTS.search_cancelled(session.name)
    # Round 67: the game expects NotifyMatchmakingFailed (0x0A) with RSLT=SESSION_CANCELED (4). Without
    # the notice it considered the search alive and would not search again until back at the main menu.
    game_notice(session, session, 0x0A, [("MAXF", 100), ("MSID", request.get("MSID", 0)),
                                         ("RSLT", 4), ("USID", session.player_id)])
    return []


def finalize_game(session, request):
    """The host has created the Xbox session: now the others can join."""
    game = GAMES.get(request.get("GID"))
    if not game:
        return []
    game.nonce = request.get("XNNC", b"")
    game.session = request.get("XSES", b"")
    broadcast(game, session, 0x47, [("GID", game.id), ("PHST", 0)])
    for player, search_id, _request in game.waiting:
        add_player(game, player, session, search_id)
    game.waiting.clear()
    return []


def update_game_session(session, request):
    game = GAMES.get(request.get("GID"))
    if game:
        game.nonce = request.get("XNNC", game.nonce)
        game.session = request.get("XSES", game.session)
    return []


def advance_game_state(session, request):
    game = GAMES.get(request.get("GID"))
    if game:
        game.state = request.get("GSTA", game.state)
        broadcast(game, session, 0x64, [("GID", game.id), ("GSTA", game.state)])
    return []


def set_player_capacity(session, request):
    """With a 2nd pad the game adjusts the slots and waits for NotifyGameCapacityChange before going on."""
    game = GAMES.get(request.get("GID"))
    if game:
        game.request["PCAP"] = list(request.get("PCAP", [0, game.slots]))
        broadcast(game, session, 0x6F, [("CAP", List(T_INT, game.request["PCAP"])), ("GID", game.id),
                                        ("TCAP", request.get("TCAP", 0))])
    return []


def set_player_attributes(session, request):
    """The game announces the guest as a player attribute ({"Guest": "Name(1)"})."""
    game = GAMES.get(request.get("GID"))
    if game:
        pid, changed = request.get("PID", session.player_id), request.get("ATTR", {})
        game.player_attrs.setdefault(pid, {}).update(changed)
        broadcast(game, session, 0x5A, [("ATTR", Map(T_STR, T_STR, changed)), ("GID", game.id),
                                        ("PID", pid)])
    return []


def set_game_settings(session, request):
    game = GAMES.get(request.get("GID"))
    if game:
        game.request["GSET"] = request.get("GSET", 0)
        broadcast(game, session, 0x6E, [("ATTR", game.request["GSET"]), ("GID", game.id)])
    return []


def set_game_attributes(session, request):
    game = GAMES.get(request.get("GID"))
    if game:
        changed = request.get("ATTR", {})
        game.request["ATTR"] = {**game.request.get("ATTR", {}), **changed}
        broadcast(game, session, 0x50, [("ATTR", Map(T_STR, T_STR, changed)), ("GID", game.id)])
    return []


def update_mesh(session, request):
    """The game reports who it connected to (STAT 2) or could not reach (STAT 0)."""
    game = GAMES.get(request.get("GID"))
    if not game:
        return []
    for target in request.get("TARG", []):
        status = target.get("STAT", 0)
        # the host reports about the guest; the guest, about itself
        pid = target.get("PID") if session is game.host else session.player_id
        if status == 0:  # no connection: remove them so the game does not stay frozen
            dropped = next((p for p in game.players if p.player_id == pid), None)
            drop_player(game, pid, session, reason=1)
            # Round 52: the removed player only got "player removed" and kept waiting
            # (Desktop frozen 01:46 and 02:05, never back to the menu). They are also told that the
            # match no longer exists, just as when the host leaves.
            if dropped is not None and dropped is not session and game.id in GAMES:
                game_notice(dropped, session, 0x10, [("GID", game.id), ("REAS", 4)])
            continue
        if status != 2 or pid in game.connected:
            continue
        # Round 71: "player connected" is announced when the HOST confirms it. With only the guest's
        # report, the host received it before finishing connecting: the 3 times the game never asked
        # for statistics the guest had reported first (3 of 6); with the host first, none of 19.
        # the host first, none of 19.
        if session is not game.host:
            continue
        game.connected.add(pid)
        broadcast(game, session, 0x74, [("GID", game.id), ("PID", pid),
                                        ("STAT", PLAYER_CONNECTED)])
        broadcast(game, session, 0x1E, [("GID", game.id), ("PID", pid)])
    return []


def drop_player(game, player_id, sender, reason=6, context=0):
    leaving = next((p for p in game.players if p.player_id == player_id), None)
    if not leaving:
        return
    if leaving is game.host and len(game.players) > 1 and HOST_LEAVE_GRACE_S > 0:
        # Round 55: when the host left first, the server sent the guest "player removed" + "match
        # closed" just as the guest was already leaving on its own; the guest's game was left in an
        # odd state and the next match (search or create) always failed (10:38 today and 02:00
        # yesterday; when the guest left first it never failed: 01:59).
        # Now the host leaves silently: the guest leaves on its own (removePlayer) as when it goes
        # first. If it has not done so within GRACE seconds, close the old way.
        game.players.remove(leaving)
        game.connected.discard(player_id)
        LOG(f"MATCH {game.id}: the host left; guest not told (waiting {HOST_LEAVE_GRACE_S} s)")

        def late_close(game=game, sender=sender):
            if GAMES.get(game.id) is game:
                for other in list(game.players):
                    game_notice(other, sender, 0x10, [("GID", game.id), ("REAS", 4)])
                close_game(game)
                LOG(f"MATCH {game.id}: the guest did not leave on its own; closed")
        timer = threading.Timer(HOST_LEAVE_GRACE_S, late_close)
        timer.daemon = True
        timer.start()
        return
    broadcast(game, sender, 0x28, [("CNTX", context), ("GID", game.id), ("PID", player_id),
                                   ("REAS", reason)])
    game.players.remove(leaving)
    game.connected.discard(player_id)
    if leaving is game.host or not game.players:
        for other in list(game.players):
            # Round 60: each remaining player gets confirmation that THEY left (0x28 with their own PID),
            # as when leaving on their own. Without this, the guest asked to leave an already closed
            # match, got nothing and kept the Xbox session undeleted (could not
            # create another match).
            game_notice(other, sender, 0x28, [("CNTX", 0), ("GID", game.id),
                                              ("PID", other.player_id), ("REAS", 4)])
            game_notice(other, sender, 0x10, [("GID", game.id), ("REAS", 4)])  # match closed
        close_game(game, sender)


def leave_all(session, sender):
    """Removes the player from any earlier search or match."""
    SEARCHING[:] = [entry for entry in SEARCHING if entry[0] is not session]
    for game in list(GAMES.values()):
        game.waiting = [entry for entry in game.waiting if entry[0] is not session]
        if session in game.players:
            drop_player(game, session.player_id, sender)


def destroy_game(session, request):
    """destroyGame: the game closes its arena (createGame match). Before it was ignored and each
    arena stayed in GAMES for ever. Only closed if its host asks, it is an arena
    (not born from a search) and nobody else is inside; matched games are still
    closed with removePlayer, as before."""
    game = GAMES.get(request.get("GID"))
    if game and game.host is session and not game.matchmade and game.players == [session]:
        close_game(game)
    return []


def remove_player(session, request):
    game = GAMES.get(request.get("GID"))
    if game:
        matchmade = game.matchmade
        drop_player(game, request.get("PID"), session, request.get("REAS", 6),
                    request.get("CNTX", 0))
        if matchmade and "--cut-connection" in sys.argv:
            # Round 56: "kill" the game's state when the match ends. The server cannot touch the game's
            # memory, but it CAN cut its Blaze connection: the game treats it as lost,
            # destroys its GameManager/ConnApi and signs in again as on a clean start.
            def cut(session=session):
                try:
                    LOG(f"CUT: closing the Blaze connection of [{session.player_id}] so the game resets its network")
                    session.conn.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
            t = threading.Timer(3.0, cut)
            t.daemon = True
            t.start()
    return []


HANDLERS.update({
    (0x04, 0x01): create_game,
    (0x04, 0x02): destroy_game,
    (0x04, 0x03): advance_game_state,
    (0x04, 0x04): set_game_settings,
    (0x04, 0x05): set_player_capacity,
    (0x04, 0x08): set_player_attributes,
    (0x04, 0x09): join_game,
    (0x04, 0x07): set_game_attributes,
    (0x04, 0x0B): remove_player,
    (0x04, 0x0D): start_matchmaking,
    (0x04, 0x0E): cancel_matchmaking,
    (0x04, 0x0F): finalize_game,
    (0x04, 0x1A): update_game_session,
    (0x04, 0x1D): update_mesh,
})
NAMES.update({(0x04, n): "GameManager." + name for n, name in {
    0x01: "createGame", 0x02: "destroyGame", 0x03: "advanceGameState", 0x04: "setGameSettings",
    0x05: "setPlayerCapacity", 0x07: "setGameAttributes", 0x08: "setPlayerAttributes",
    0x09: "joinGame", 0x0B: "removePlayer", 0x0D: "startMatchmaking", 0x0E: "cancelMatchmaking",
    0x0F: "finalizeGameCreation", 0x11: "listGames", 0x12: "setPlayerCustomData",
    0x13: "replayGame", 0x15: "joinGameByGroup", 0x16: "leaveGameByGroup",
    0x1A: "updateGameSession", 0x1D: "updateMeshConnection", 0x64: "getGameListSnapshot",
    0x65: "getGameListSubscription", 0x67: "getFullGameData",
}.items()})


# ---------------------------------------------------------------- Red

# ---- Arena Challenges (experiment, 23-dic): stat group + asynchronous stats ----
ARENA_STATS = ("wins", "losses", "bronzeEarned", "silverEarned", "goldEarned", "platinumEarned",
               "diamondEarned", "totalTimePlayed", "totalGamesPlayed", "totalGamesNotFinished")


def stat_group(_session, request):
    name = request.get("NAME") or ""
    stats = ARENA_STATS if name == "ArenaStats" else ()
    rows = [Group([("CATG", name), ("DFLT", "0"), ("DRVD", 0), ("FRMT", "%d"), ("KIND", ""),
                   ("LDSC", n), ("META", ""), ("NAME", n), ("SDSC", n), ("TYPE", 0)]) for n in stats]
    return [("DESC", name), ("META", ""), ("NAME", name), ("STAT", List(T_GROUP, rows))]


def stats_async(session, request):
    """getStatsByGroupAsync: empty reply, then GetStatsAsyncNotification (0x7/0x32) with the same view id."""
    ids = request.get("EID")
    ids = list(getattr(ids, "items", ids) or [])
    name = request.get("NAME") or "ArenaStats"
    rows = [Group([("EID", i), ("POFF", 0), ("STAT", List(T_STR, ["0"] * len(ARENA_STATS)))]) for i in ids]
    data = [("GRNM", name), ("KEY", "No_Scope_Defined"), ("LAST", 1),
            ("STS", Group([("STAT", List(T_GROUP, rows))])), ("VID", request.get("VID") or 0)]
    session.after_reply.append(frame(0x07, 0x32, NOTIFY, 0, encode(data)))
    return []


HANDLERS[(0x07, 0x04)] = stat_group
HANDLERS[(0x07, 0x10)] = stats_async


def leaderboard_tree(session, request):
    """getLeaderboardTreeAsync (JamNet, ArenaChallenges): empty reply, then one GetLeaderboardTreeNotification
    (0x7/0x33) per node, LAST on the final one. The game walks root -> folder -> subfolder -> leaderboard.
    CHDS != 0 makes a node a folder; its children are the NDIDs in [CHDS, CHDE). The root is the node whose
    NAME is the requested one, and RTNM must be that name in every node."""
    name = request.get("NAME") or ""
    tree = ((name, name, 2, 3), (name + "_C1", "Arena", 3, 4), (name + "_S1", "Weekly", 4, 5),
            (name + "_L1", "Wins", 0, 0))
    for number, (node_name, title, first, end) in enumerate(tree, 1):
        node = [("CHDE", end), ("CHDS", first), ("LAST", int(number == len(tree))), ("NAME", node_name),
                ("NDID", number), ("RTNM", name), ("SDES", title)]
        session.after_reply.append(frame(0x07, 0x33, NOTIFY, 0, encode(node)))
    return []


# The 28 columns the Arena screen reads from a leaderboard (tables at 0x82B4FEA0 / 0x82B4FED8).
ARENA_COLUMNS = ("assists", "timesOnFire", "teamOnFire", "points", "shoves", "alleyOops", "blocks",
                 "putBacks", "steals", "dunks", "jumpShots", "totalBbdsSmashed", "layups", "taunts")
ARENA_COLUMNS += tuple("coop_" + c for c in ARENA_COLUMNS)


def leaderboard_group(_session, request):
    """getLeaderboardGroup: the columns of one leaderboard. The game caches it under BNAM."""
    name = request.get("NAME") or ""
    columns = [Group([("CATG", "ArenaStats"), ("DFLT", "0"), ("DRVD", 0), ("FRMT", "%d"), ("KIND", ""),
                      ("LDSC", c), ("META", ""), ("NAME", c), ("SDSC", c), ("TYPE", 0)]) for c in ARENA_COLUMNS]
    return [("ASCD", 0), ("BNAM", name), ("DESC", name), ("LBSZ", 1), ("LIST", List(T_GROUP, columns)),
            ("META", ""), ("NAME", name), ("SNAM", ARENA_COLUMNS[0])]


def leaderboard_rows(session, ids):
    """LeaderboardStatValues with one row of zeros per id."""
    names = {s.player_id: s.name for s in list(ONLINE)}
    names[session.player_id] = session.name
    rows = [Group([("ENAM", str(names.get(i) or "")), ("ENID", i), ("RANK", rank), ("RSTA", "0"),
                   ("STAT", List(T_STR, ["0"] * len(ARENA_COLUMNS)))]) for rank, i in enumerate(ids, 1)]
    return [("LDLS", List(T_GROUP, rows))]


def leaderboard(session, _request):
    """getLeaderboard / getCenteredLeaderboard: only the player who asks."""
    return leaderboard_rows(session, [session.player_id])


def filtered_leaderboard(session, request):
    """getFilteredLeaderboard: the ids in IDLS (the player, or the player's friends)."""
    return leaderboard_rows(session, request.get("IDLS") or [])


HANDLERS[(0x07, 0x11)] = leaderboard_tree
HANDLERS[(0x07, 0x0A)] = leaderboard_group
HANDLERS[(0x07, 0x0C)] = leaderboard
HANDLERS[(0x07, 0x0D)] = leaderboard
HANDLERS[(0x07, 0x0E)] = filtered_leaderboard
NAMES.update({(0x07, n): "Stats." + name for n, name in (
    (0x0A, "getLeaderboardGroup"), (0x0C, "getLeaderboard"), (0x0D, "getCenteredLeaderboard"),
    (0x0E, "getFilteredLeaderboard"), (0x10, "getStatsByGroupAsync"), (0x11, "getLeaderboardTreeAsync"))})


def read_exact(conn, n):
    data = b""
    while len(data) < n:
        chunk = conn.recv(n - len(data))
        if not chunk:
            raise ConnectionError("the game closed the connection")
        data += chunk
    return data


def handle_client(conn, addr, port, my_ip, log):
    log(f"BLAZE {port}: connection from {addr[0]}:{addr[1]}")
    session = Session(ANNOUNCE(addr[0]) if ANNOUNCE else my_ip, conn)
    session.ip = addr[0]
    # Round 52: without this, a game that hangs or vanishes without closing the connection left its
    # search/match for ever, and a send to a hung game could block STATE_LOCK
    # (and with it every player). Now the connection dies after IDLE_CONN_S without messages.
    conn.settimeout(IDLE_CONN_S)
    try:
        conn.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
    except OSError:
        pass
    try:
        while True:
            header = read_exact(conn, 12)
            session.last_rx = time.monotonic()
            length, comp, cmd, _err, kind, options, seq = struct.unpack(">HHHHBBH", header)
            if options & 0x10:  # large frame: 2 more length bytes
                length |= int.from_bytes(read_exact(conn, 2), "big") << 16
            if ACCOUNTS is not None and length > 262144:
                raise ConnectionError("trama demasiado grande")
            body = read_exact(conn, length)
            name = NAMES.get((comp, cmd), "DESCONOCIDO")
            request = decode(body)
            who = f"[{session.player_id} {session.name}]"
            log(f"BLAZE {port}: <- {who} {name} ({comp:#x}/{cmd:#x}) tipo={kind:#x} seq={seq}\n"
                f"    {request}\n    crudo: {body.hex()}")
            if kind != REQUEST:
                continue
            handler = HANDLERS.get((comp, cmd))
            with STATE_LOCK:
                reply = encode(handler(session, request)) if handler else b""
                session.send(frame(comp, cmd, RESPONSE, seq, reply))
                log(f"BLAZE {port}: -> respondido {name}"
                    + ("" if handler else " (empty: not yet known what to answer)"))
                for notice in session.after_reply:
                    session.send(notice)
                    log(f"BLAZE {port}: -> aviso posterior ({len(notice)} bytes)")
                session.after_reply.clear()
            if (comp, cmd) == (0x7802, 0x14):
                session.send(network_notification(session))
                log(f"BLAZE {port}: -> network address updated notice")
            if (comp, cmd) in LOGINS:
                session.send(login_notifications(session))
                log(f"BLAZE {port}: -> user connected notices")
    except (OSError, ConnectionError) as e:
        log(f"BLAZE {port}: connection closed ({e})")
    finally:
        session.closed = True
        ONLINE.discard(session)
        # if the same player already signed in again on another connection, their invitations still count
        if ACCOUNTS is not None and session in NAMED and session.name.lower() not in connected_names():
            ACCOUNTS.game_closed(session.name)
        NAMED.discard(session)
        with STATE_LOCK:
            leave_all(session, None)
            leave_playgroups(session, None)
        conn.close()


def serve(sock, port, my_ip, log):
    while True:
        conn, addr = sock.accept()
        threading.Thread(target=handle_client, args=(conn, addr, port, my_ip, log),
                         daemon=True).start()


TUNNEL_PORT = 3659


def start_tunnel_relay(my_ip, log, bind_ip=None, local_game=False):
    """Relay on port 3659 of THIS server.

    In every test both games send their match traffic to the server IP, port 3659. Here it is
    received and forwarded to the other games, sent from 3659, which is where each game
    expects the answer from.

    local_game: someone also plays on this PC. Their Xenia listens on 0.0.0.0:3659 and the relay
    on THIS_PC_IP:3659 (Windows allows both; whatever arrives at that IP goes to the relay).
    The game on this PC gets it by broadcast, which is sent from IP:3659 as it expects. The
    broadcast also reaches the other game and the relay itself: the relay discards its
    echo; the other game gets a copy of its own data (it should ignore it).
    """
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((my_ip if local_game else (bind_ip or my_ip), TUNNEL_PORT))
    if local_game:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    peers = []  # games on other PCs
    state = {"count": 0, "last": time.monotonic(), "local": 0}
    echoes = []  # (when, data) broadcast: Windows also returns them to us
    # Round 28: the first hello from this PC's game arrived before the other game and was
    # lost; it is kept and delivered as soon as the other appears.
    held_local = []  # (when, data)
    # The broadcast also reaches the other game (a copy of its own). So that the FIRST thing it
    # gets "from the server" comes from this PC's game and not its own echo, nothing of its
    # own is broadcast until something from this PC's game has been delivered to it.
    served = set()  # other games that already got something from this PC's game
    last_seen = {}
    backlog = []  # (when, from whom, data) from games on other PCs, last 3 s
    # Round 50: capture of ALL UDP going through the relay (both directions) in udp-captura.log
    cap = open("udp-captura.log", "a", buffering=1, encoding="utf-8") if "--capture-udp" in sys.argv else None
    if cap is not None:
        cap.write(f"==== captura UDP iniciada {time.strftime('%d/%m %H:%M:%S')} (hora, origen, bytes, cabecera, "
                  "-> copias reenviadas)\n")

    def is_echo(data):
        limit = time.monotonic() - 1
        echoes[:] = [e for e in echoes if e[0] > limit]
        for i, (_, sent) in enumerate(echoes):
            if sent == data:
                del echoes[i]
                return True
        return False

    def run():
        while True:
            try:
                data, sender = sock.recvfrom(65535)
            except OSError:
                continue
            # this PC's game sends from its port 3659 (and the broadcast comes back from there)
            from_here = local_game and sender == (my_ip, TUNNEL_PORT)
            if from_here and is_echo(data):
                continue
            now = time.monotonic()
            if cap is not None:  # --capture-udp: one line per packet (time, sender, bytes, header)
                try:
                    cap.write(f"{time.strftime('%H:%M:%S')}.{int((time.time() % 1) * 1000):03d} "
                              f"{sender[0]}:{sender[1]} {len(data)} {data[:56].hex()} "
                              f"-> {len([p for p in peers if p != sender])}\n")
                except OSError:
                    pass
            last_seen[sender] = now
            for peer in list(peers):  # silent 5 s: match over; the next one starts from scratch
                if now - last_seen.get(peer, now) > 5:
                    peers.remove(peer)
                    served.discard(peer)
                    log(f"TUNNEL 3659: {peer[0]}:{peer[1]} stopped sending; forgotten")
            # Round 38: what a game sent before the other appeared was kept only for this PC's game.
            # With the relay on another machine the first tunnel hello (flag 0) of whoever arrived
            # first was lost; the other completed the handshake and this one waited for ever.
            # Now everyone's are kept (last 3 s).
            backlog[:] = [b for b in backlog if b[0] > now - 3][-200:]
            if not from_here and sender not in peers:
                peers.append(sender)
                log(f"TUNNEL 3659: new game {sender[0]}:{sender[1]} ({len(peers)} so far)")
                early = [d for t, src, d in backlog if src != sender]
                for old in early:  # hellos from other games that arrived before this one
                    if cap is not None:  # round 74: the capture also records what was forwarded late
                        cap.write(f"guardado -> {sender[0]} {len(old)} {old[:56].hex()}\n")
                    try:
                        sock.sendto(old, sender)
                    except OSError:
                        pass
                if early:
                    log(f"TUNNEL 3659: delivered {len(early)} stored packets from other "
                        f"juegos a {sender[0]}")
                recent = [d for t, d in held_local if t > time.monotonic() - 5]
                for old in recent:  # hellos from this PC's game that had no destination
                    try:
                        sock.sendto(old, sender)
                        served.add(sender)
                    except OSError:
                        pass
                if recent:
                    log(f"TUNEL 3659: entregados {len(recent)} paquetes guardados a {sender[0]}")
                held_local.clear()
            if from_here and not peers:
                held_local.append((time.monotonic(), data))
            if not from_here:
                backlog.append((now, sender, data))
            state["count"] += 1
            if from_here:
                state["local"] += 1
            if state["count"] <= 80:  # complete: to see whether the handshake advances on each side
                who = "game on this PC" if from_here else f"{sender[0]}:{sender[1]}"
                log(f"TUNEL 3659: {who} manda {len(data)} bytes: {data[:64].hex()}")
            for peer in peers:
                if peer != sender:
                    try:
                        sock.sendto(data, peer)
                        if from_here:
                            served.add(peer)
                    except OSError:
                        pass
            if local_game and not from_here and sender in served:
                echoes.append((time.monotonic(), data))
                try:
                    sock.sendto(data, ("255.255.255.255", TUNNEL_PORT))
                except OSError:
                    pass
            if time.monotonic() - state["last"] > 5:
                state["last"] = time.monotonic()
                log(f"TUNNEL 3659: {state['count']} packets ({state['local']} from the game on "
                    "this PC), other games: " + ", ".join(f"{p[0]}:{p[1]}" for p in peers))

    threading.Thread(target=run, daemon=True).start()
    log(f"TUNNEL 3659: listening on {my_ip}:{TUNNEL_PORT} (UDP)")


def player_status(key):
    """Presence for the friends list: 'partida' (match), 'buscando' (searching) or '' (accounts.status_of)."""
    for game in list(GAMES.values()):
        if len(game.players) >= 2 and any((getattr(p, "name", "") or "").lower() == key for p in list(game.players)):
            return "partida"
    for entry in list(SEARCHING):
        if (getattr(entry[0], "name", "") or "").lower() == key:
            return "buscando"
    return ""


def game_rivals(key):
    """Names of the other players in this account's newest match (to mute them in the client)."""
    best = None
    for game in list(GAMES.values()):
        names = [getattr(p, "name", "") or "" for p in list(game.players)]
        if key in [n.lower() for n in names] and len(names) >= 2 and (best is None or game.id > best[0]):
            best = (game.id, [n for n in names if n and n.lower() != key])
    return best[1] if best else []


def _blocked_in(game):
    """True if two players in the match have blocked each other (the current match is not cut)."""
    names = [getattr(p, "name", None) for p in list(game.players)]
    names = [n for n in names if n]
    return any(ACCOUNTS.blocked(a, b) for i, a in enumerate(names) for b in names[i + 1:])


def relay_group(ip, skip_blocked=True):
    """Round 46: key of the match (its players' IPs) a player belongs to, or None.
    The newest match with 2 or more players containing that IP is used (Blaze knows who
    plays with whom); this way the UDP relay can serve several matches at once."""
    best = None
    for game in list(GAMES.values()):
        ips = {getattr(p, "ip", None) for p in list(game.players)}
        ips.discard(None)
        if skip_blocked and ACCOUNTS is not None and _blocked_in(game):  # a block between them: no voice relay
            continue
        if ip in ips and len(game.players) >= 2 and (best is None or game.id > best[0]):
            best = (game.id, frozenset(ips))
    return best[1] if best else None


def voice_identify(ip, name):
    return ACCOUNTS.voice_name(ip, name) if ACCOUNTS is not None else None


def voice_together(a_ip, a, b_ip, b):
    """Voice: with both accounts confirmed, same room or match hear each other (no block between them);
    an old client (no name) still goes by match only, like the game relay."""
    if a and b:
        if ACCOUNTS.blocked(a, b):
            return False
        if ACCOUNTS.same_room(a.lower(), b.lower()):
            return True
        group = relay_group(a_ip, skip_blocked=False)
    else:
        group = relay_group(a_ip)
    return bool(group) and b_ip in group


def start_tunnel_relay_multi(my_ip, log, bind_ip=None, port=None):
    """UDP 3659 relay for SEVERAL matches at once (server that does not play, 'like a console' mode:
    players only send to the server, no ports to open on their routers).
    Like start_tunnel_relay, but what a game sends is only forwarded to those in ITS match
    (per relay_group). Hellos from the first arrival are kept 3 s for the later one."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((bind_ip or my_ip, port or TUNNEL_PORT))
    groups = {}     # match key -> {"peers": [(ip, port)], "backlog": [(t, from, data)], "n": packets}
    last_seen = {}  # (ip, port) -> last packet
    state = {"count": 0, "last": time.monotonic()}

    def run():
        while True:
            try:
                data, sender = sock.recvfrom(65535)
            except OSError:
                continue
            now = time.monotonic()
            last_seen[sender] = now
            for key, grp in list(groups.items()):  # silent 5 s: over; the next one starts from scratch
                for peer in list(grp["peers"]):
                    if now - last_seen.get(peer, now) > 5:
                        grp["peers"].remove(peer)
                        log(f"TUNNEL 3659: {peer[0]}:{peer[1]} stopped sending; forgotten")
                if not grp["peers"]:
                    del groups[key]
            if ACCOUNTS is not None and not ACCOUNTS.authorized(sender[0]):
                continue  # over the internet nothing from strangers is forwarded
            key = relay_group(sender[0])
            grp = groups.setdefault(key, {"peers": [], "backlog": [], "n": 0})
            grp["backlog"][:] = [b for b in grp["backlog"] if b[0] > now - 3][-200:]
            if sender not in grp["peers"]:
                grp["peers"].append(sender)
                grp["n"] = 0  # [DIAG] log the start of each connection again
                names = ",".join(sorted(key)) if key else "no match"
                log(f"TUNNEL 3659: new game {sender[0]}:{sender[1]} in match [{names}] "
                    f"({len(grp['peers'])} so far; active matches: {len(groups)})")
                early = [d for t, src, d in grp["backlog"] if src != sender]
                for old in early:  # hellos from games in ITS match that arrived before
                    try:
                        sock.sendto(old, sender)
                    except OSError:
                        pass
                if early:
                    log(f"TUNEL 3659: entregados {len(early)} paquetes guardados a {sender[0]}")
            grp["backlog"].append((now, sender, data))
            grp["n"] += 1
            state["count"] += 1
            if grp["n"] <= 150:  # [DIAG] remove before release
                to = " ".join(p[0] for p in grp["peers"] if p != sender) or "nadie"
                log(f"TUNEL 3659: {sender[0]}:{sender[1]} -> {to} manda {len(data)} bytes: {data[:48].hex()}")
            for peer in grp["peers"]:
                if peer != sender:
                    try:
                        sock.sendto(data, peer)
                    except OSError:
                        pass
            if now - state["last"] > 5:
                state["last"] = now
                log(f"TUNEL 3659: {state['count']} paquetes, {len(groups)} partidas: " + " | ".join(
                    ",".join(f"{p[0]}:{p[1]}" for p in g["peers"]) for g in groups.values()))

    threading.Thread(target=run, daemon=True).start()
    try:  # voice between players: separate relay (voice.py); if it fails, the game carries on
        import voice
        voice.start(bind_ip or my_ip, relay_group, lambda ip: ACCOUNTS is None or ACCOUNTS.authorized(ip), log,
                  identify=voice_identify, together=voice_together)
    except Exception as error:
        log(f"VOICE: not available ({error!r})")
    log(f"TUNNEL 3659: multi-match relay listening on {bind_ip or my_ip}:{port or TUNNEL_PORT} (UDP)")
    return sock


def start(my_ip, log, bind_ip=None):
    global LOG
    LOG = log
    for port in (REDIRECTOR_PORT, BLAZE_PORT):
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        if not sys.platform.startswith("win"):
            # Linux (Batocera/cloud): on restart, just-closed connections leave the port busy for ~2 min
            # and the server crashed on start. Not set on Windows: there
            # it would allow two servers on the same port at once.
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind((bind_ip or my_ip, port))
        sock.listen(8)
        threading.Thread(target=serve, args=(sock, port, my_ip, log), daemon=True).start()
    log(f"Blaze server ready: redirector {REDIRECTOR_PORT}, main {BLAZE_PORT}")
