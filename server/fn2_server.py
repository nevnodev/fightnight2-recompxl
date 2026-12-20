#!/usr/bin/env python3
"""Fight Night Round 2 (recomp) online server: lobby codes, UDP hole punching and a relay fallback.

Python 3.8+, standard library plus the "cryptography" package for accounts (Ubuntu: python3-cryptography). Anyone can
run one; the game asks the player for a server's address.

  python3 fn2_server.py --name "My Server" [--port 41960] [--bind 0.0.0.0] [--state DIR] [--open]
                        [--auth none|code|offer|password] [--register open|closed]
  python3 fn2_server.py account list | new EMAIL NICK | role EMAIL owner|admin|player | ban EMAIL [--reason ..] |
                        unban EMAIL | code EMAIL | remove EMAIL                       (player accounts, see fn2_accounts.py)
  python3 fn2_server.py invite new [--note "who it is for"] | list | revoke CODE   (protocol 2 invite codes)

Protocol 3 (this build of the game): players have accounts (email, nickname, an FN code sent by email; see
fn2_accounts.py) and everything between a game and the server is encrypted. The server has a key pair (made at first
start, kept in the state folder); its public key comes in INFO3_R and the game keeps it with the server's address. Each
game run makes its own key pair; the two make a shared key (X25519, then keyed BLAKE2b-256 of b"FN2S key" + client
public + server public) and every message is sealed with ChaCha20-Poly1305 (12-byte random nonce):
  9    INFO3     c->s  nonce u32, zeros up to 96 bytes in all (so the answer is never bigger than the question)
  10   INFO3_R   s->c  nonce u32, protocol u16, players u16, lobbies u16, flags u8 (1 accounts, 2 emails FN codes), server public (32),
                       name_len u8, name
  0x20 SEALED    c->s  client public (32), nonce (12), sealed message, tag (16); additional data: the first 5 bytes
  0x21 SEALED    s->c  nonce (12), sealed message, tag (16); additional data: the first 5 bytes
A sealed message is type u8, request id u32 and its fields; strings are u8 length + UTF-8. Answers carry the request's id.
  0x10 CHECK_EMAIL  email                         -> 0x11 EMAIL_R  status u8, nickname (when known)
  0x12 REGISTER     email, nickname               -> 0x13 RESULT   status u8, seconds to wait u32
  0x14 NEW_CODE     email                         -> 0x13 RESULT   (a new FN code by email: one lost)
  0x15 SIGN_IN      email, FN code, device (16)   -> 0x16 WELCOME  status u8, login pass (16), role u8, nickname
  0x17 RESUME       login pass (16), device (16)  -> 0x16 WELCOME  (login pass zeros)
  0x18 LIST         build u32, first u8           -> 0x19 FIGHTS   status u8, total u8, first u8, count u8, then
                                                     each fight: code (4), host's nickname, its rules (strings)
  0x1A PLAYERS_ASK  first u16 (admins)          -> 0x1B PLAYERS  status u8, total u16, first u16, count u8, then each:
                                                     account u32, role u8, flags u8 (1 banned, 2 online), nickname
  0x1C ADMIN_ACT    account u32, action u8 (1 ban, 2 unban, 3 email a new FN code, 4 make admin, 5 make player;
                    4 and 5 the owner's only, 6 a new FN code shown to the admin), reason -> 0x13 RESULT (+ the code, for 6)
  0x1D SET_SERVER   name, welcome message (the owner's; empty: unchanged), then an optional rollback byte (0 or none
                    unchanged, 1 off, 2 on), then an optional classic loading byte (0 or none unchanged, 1 off, 2 10 s,
                    3 20 s, 4 30 s)                             -> 0x13 RESULT
  0x1E SIGN_IN_PW   email, password, device (16)  -> 0x16 WELCOME
  0x1F MAIL_CODE    email                         -> 0x13 RESULT   (a six-digit one-time code by email, to set a password)
  0x22 SET_PASSWORD email, one-time code, password, device (16) -> 0x16 WELCOME (signs in; the code may be empty on a
                    server that sends no email, for the account this game key signed in or registered as, with no
                    password yet). With no password and a code: the code checked alone -> 0x13 RESULT (OK or
                    BAD_CODE; nothing changes, no sign-in), so the game asks for the password only once the code is right
  0x23 GUEST        nickname                      -> 0x16 WELCOME  (--auth none: no accounts, a nickname only)
  WELCOME ends with the server's welcome message (a string), then a byte: 1 set a password now (nothing else is
  allowed until then), 2 the server offers passwords and this account has none. SIGN_IN and RESUME end with a
  features byte (1: the game knows passwords; a game without it gets NEED_UPDATE where passwords are required).
  EMAIL_R ends with a byte: 1 the account has a password. INFO3_R's flags: 1 accounts, 2 emails, 4 passwords,
  8 passwords required, 16 nicknames only (no accounts), 32 no new accounts from the game.
  3    HOST         build u32, local ip (4), local port u16, the rules (a string, said in LIST) -> 4 HOSTED  code (4)
                    then an optional flags byte: 1 private (never in LIST; joined by its code), 2 the game can rewind
  0x24 PAGE        page id, input, build u32, package (the launcher's SHA-256, or empty), row kinds known u32
                                                                           -> 0x25 PAGE_R status, a server page (fn2_pages.py)
  INFO3_R flag 64: the server has pages (the game adds MORE to its menu and asks "@start" after signing in).
  INFO3_R flag 128: fights on this server use rollback netcode (the owner's setting; the sealed PEER then ends with a
  flags byte after the nickname, 1 rollback, fixed for the session when it pairs, so both sides agree), then a byte:
  the seconds both games hold the loading screen before a fight (the owner's classic loading setting, 0 none; the
  game's own setting is used when there is none, older games stop reading at the flags byte).
  INFO3_R ends, after the server's name, with that classic loading byte too (seconds), for the owner's settings row.
  5    JOIN         build u32, code (4), local ip (4), local port u16, then an optional flags byte (2 the game can
                    rewind: a session uses rollback only when the server's setting is on and both games can)
                                                                           -> 6 PEER    session u32, side u8, public ip,
                                                    public port u16, local ip, local port u16, the other's nickname
  8    BYE          session u32 (0: stop hosting)                          ;  7 ERROR   reason u8 (as below, and
                                                                                         6 not signed in)
Hosting and joining need a sign-in (SIGN_IN or RESUME) under the same game key first. Status values: fn2_accounts.py.

Protocol 2 (the first online build) still works alongside, with invite codes, unencrypted:

Invite codes: unless --open, the server answers only players with a valid invite code (eight letters and digits,
written XXXX-XXXX). Each player gets their own, so one can be revoked alone. The codes live in a JSON file (--invites,
default /var/lib/fn2-server/invites.json), which the running server reads again within 5 s of a change. Messages
without a valid code get at most a short refusal (never more bytes than they sent) and nothing is relayed for them; an
address that keeps sending wrong codes is ignored for a while.

The server never sees a fight's contents as such. A host asks for a code; a joiner sends that code; the server tells
each the other's public and local address and a session number. The two games then call each other directly (hole
punching). Where that fails they keep talking through the server, which forwards their packets unchanged (the relay):
any datagram from a paired address that is not a server message goes to the other one.

Every server message starts with the magic b"FN2S" and a type byte; numbers are little-endian.
  Every client message carries the player's invite code right after its nonce: 8 ASCII bytes (no dash; spaces when
  the player has none).
  1 INFO      c->s  nonce u32
  2 INFO_R    s->c  nonce u32, protocol u16, players u16, lobbies u16, name_len u8, name (UTF-8)
  3 HOST      c->s  nonce u32, build u32, local ip (4 bytes), local port u16     (again every second while waiting)
  4 HOSTED    s->c  nonce u32, code (4 ASCII letters)
  5 JOIN      c->s  nonce u32, build u32, code (4), local ip (4), local port u16  (again until PEER or ERROR)
  6 PEER      s->c  nonce u32, session u32, side u8, public ip (4), public port u16, local ip (4), local port u16
  7 ERROR     s->c  nonce u32, reason u8 (1 no such code, 2 another game version, 3 server full, 4 too many requests,
                                         5 invite code needed or not valid)
  8 BYE       c->s  session u32 (or 0 with the host's nonce: stop hosting)
"""
import argparse
import asyncio
import concurrent.futures
import hashlib
import json
import logging
import os
import secrets
import socket
import struct
import time

try:
    from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
    from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
    from cryptography.hazmat.primitives import serialization
except ImportError:  # accounts (protocol 3) need it; protocol 2 runs without
    X25519PrivateKey = None

import fn2_accounts as acc
import fn2_pages

MAGIC = b"FN2S"
PROTOCOL = 2
INFO, INFO_R, HOST, HOSTED, JOIN, PEER, ERROR, BYE = range(1, 9)
E_NO_CODE, E_VERSION, E_FULL, E_RATE, E_INVITE = 1, 2, 3, 4, 5
INVITE_LETTERS = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"  # no I, O, 0 or 1
BAD_INVITES_BEFORE_BAN = 10
BAN_SECONDS = 600
DEFAULT_STATE = "/var/lib/fn2-server"
INFO3, INFO3_R, SEALED_C, SEALED_S = 9, 10, 0x20, 0x21
CHECK_EMAIL, EMAIL_R, REGISTER, RESULT, NEW_CODE, SIGN_IN, WELCOME, RESUME, LIST, FIGHTS, \
    PLAYERS_ASK, PLAYERS, ADMIN_ACT, SET_SERVER = range(0x10, 0x1E)
SIGN_IN_PW, MAIL_CODE, SET_PASSWORD, GUEST = 0x1E, 0x1F, 0x22, 0x23
PAGE, PAGE_R = 0x24, 0x25  # server pages (fn2_pages.py)
FLAGS2_MORE, FLAGS2_TRACKS, FLAGS2_RANDOM = 1, 2, 4
F_ACCOUNTS, F_EMAILS, F_PASSWORDS, F_PASSWORDS_ONLY, F_GUESTS, F_CLOSED, F_PAGES = 1, 2, 4, 8, 16, 32, 64  # INFO3_R flags
F_ROLLBACK = 128
C_PASSWORDS = 1           # the game's features byte (after SIGN_IN's and RESUME's device): it knows passwords
W_MUST_SET, W_MAY_SET = 1, 2  # WELCOME's last byte: set a password now (password mode) / one may be set (offer)
PLAYERS_PAGE = 8
LIST_BYTES = 420         # a FIGHTS answer's fights fit in this much (the rest on the next page)
E_SIGN_IN = 6
INFO3_SIZE = 96
KEY_IDLE = 3600.0        # a game key not heard from for this long is forgotten (the game signs in again)
BAD_SIGN_INS_BEFORE_BAN = 10

CODE_LETTERS = "ABCDEFGHJKLMNPQRSTUVWXYZ"  # no I or O (1 and 0)
LOBBY_TTL = 15.0         # a host not heard from for this long is gone
SESSION_TTL = 60.0       # a session with no packets either way for this long is over
MAX_LOBBIES_PER_IP = 4
MAX_SESSIONS = 500
RATE_PER_SEC = 40        # server messages a second from one address (relayed packets are not counted)
RELAY_BYTES_PER_SEC = 64 * 1024  # each side of a relayed session; a fight sends ~10 KB/s


def ip4(addr):
    return socket.inet_aton(addr)


def put_str(text, limit=100):
    b = text.encode("utf-8")[:limit]
    return bytes([len(b)]) + b


def get_str(data, at):
    n = data[at]
    if at + 1 + n > len(data):
        raise struct.error("short string")
    return data[at + 1:at + 1 + n].decode("utf-8", "replace"), at + 1 + n


class GameKey:
    """one game run's key: the shared key, and who signed in with it"""

    def __init__(self, key):
        self.aead = ChaCha20Poly1305(key)
        self.account, self.nick, self.role = None, "", 0
        self.registered = None        # the account this game key registered (sets its password next, with no email)
        self.must_set = False         # signed in with an FN code where passwords are required: nothing else until set
        self.seen = time.monotonic()

    def seal(self, msg):
        head = MAGIC + bytes([SEALED_S])
        nonce = secrets.token_bytes(12)
        return head + nonce + self.aead.encrypt(nonce, msg, head)


def norm_invite(code):
    return "".join(c for c in code.upper() if c in INVITE_LETTERS)


def load_invites(path):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except FileNotFoundError:
        return {}


class Invites:
    """The invite codes file, read again when it changes."""

    def __init__(self, path, open_server):
        self.path, self.open = path, open_server
        self.codes, self.mtime = {}, None
        self.reload()

    def reload(self):
        try:
            mtime = os.stat(self.path).st_mtime
        except FileNotFoundError:
            mtime = 0
        if mtime == self.mtime:
            return
        self.mtime = mtime
        try:
            self.codes = {c: v for c, v in load_invites(self.path).items() if not v.get("revoked")}
            logging.info("invite codes: %d valid", len(self.codes))
        except (OSError, ValueError) as e:
            logging.warning("invite codes file %s unreadable: %s", self.path, e)

    def check(self, raw):
        """the invite's note (who it is for) when valid, else None"""
        if self.open:
            return ""
        entry = self.codes.get(norm_invite(raw.decode("ascii", "replace")))
        return None if entry is None else entry.get("note", "")


class Lobby:
    def __init__(self, code, addr, nonce, build, local, gkey=None):
        self.code, self.addr, self.nonce, self.build, self.local = code, addr, nonce, build, local
        self.seen_first = time.monotonic()
        self.gkey = gkey  # protocol 3: the host's game key (its answers are sealed)
        self.rules = ""   # protocol 3: the host's rules, said in the join list
        self.private = False  # left out of the join list: joined by its code only
        self.can_rollback = False  # the host's game can rewind
        self.seen = time.monotonic()
        self.session = None


class Session:
    def __init__(self, sid, host, joiner, host_local, joiner_local, host_nonce, join_nonce, gkeys=(None, None),
                 rollback=False, classic=0):
        self.rollback = rollback  # the server's setting when the two paired: both sides told the same
        self.classic = classic    # the loading screen's hold, seconds (the owner's classic loading setting)
        self.sid = sid
        self.gkeys = gkeys
        self.addrs = (host, joiner)
        self.local = (host_local, joiner_local)
        self.nonces = (host_nonce, join_nonce)
        self.seen = time.monotonic()
        self.relayed = [0, 0]
        self.budget = [float(RELAY_BYTES_PER_SEC)] * 2
        self.budget_t = time.monotonic()

    def peer_msg(self, side):
        other = 1 - side
        pub_ip, pub_port = self.addrs[other]
        loc_ip, loc_port = self.local[other]
        fields = struct.pack("<IIB4sH4sH", self.nonces[side], self.sid, side, ip4(pub_ip), pub_port, loc_ip, loc_port)
        gk = self.gkeys[side]
        if gk:
            other_nick = self.gkeys[other].nick if self.gkeys[other] else ""
            return gk.seal(bytes([PEER]) + fields + put_str(other_nick, 40) + bytes([1 if self.rollback else 0, self.classic]))
        return MAGIC + bytes([PEER]) + fields


class Server(asyncio.DatagramProtocol):
    def __init__(self, name, invites, accounts=None, key=None, auth=acc.AUTH_CODE, closed=False):
        self.name = name.encode("utf-8")[:60]
        self.invites = invites
        self.accounts = accounts      # protocol 3 (None: protocol 2 only)
        self.pages = fn2_pages.Pages(os.path.join(os.getcwd(), "no-state"), self)  # serve() points it at --state
        self.key = key                # the server's X25519 private key
        self.pub = key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw) if key else b""
        self.gkeys = {}               # client public key -> GameKey
        self.answers = {}             # (client public, request id) -> [sealed answer or None while working, time]
        self.worker = concurrent.futures.ThreadPoolExecutor(max_workers=1)  # the accounts file, mail
        self.welcome = ""             # said after signing in (the owner sets it in the game)
        self.rollback = False         # fights use rollback netcode (the owner sets it in the game)
        self.classic = 0              # seconds the loading screen holds before a fight, 0 the players' own (the owner's)
        self.auth = auth              # how players sign in (--auth)
        self.closed = closed          # no new accounts from the game (--register closed)
        self.tracks_on = False        # the server's own tracks (www/tracks) given to players (the owner's switch)
        self.tracks_random = True     # ... played in a random order (each sign-in its own), else A to Z
        self.guests = 0               # nickname-only players so far (--auth none): their made-up account numbers
        if accounts:                  # the owner's name and welcome, set in the game, win over --name
            stored = accounts.meta("name")
            if stored:
                self.name = stored.encode("utf-8")[:60]
            self.welcome = accounts.meta("welcome")
            self.rollback = accounts.meta("rollback") == "1"
            self.tracks_on = accounts.meta("tracks") == "1"
            self.tracks_random = accounts.meta("tracks_random") != "0"
            stored_classic = accounts.meta("classic_loading")
            self.classic = int(stored_classic) if stored_classic in ("10", "20", "30") else 0
        self.bad = {}        # ip -> [count of wrong invites, banned until]
        self.lobbies = {}    # code -> Lobby
        self.by_host = {}    # host address -> Lobby
        self.sessions = {}   # id -> Session
        self.by_addr = {}    # address -> (Session, side)
        self.rate = {}       # address -> [window start, count]
        self.transport = None

    def connection_made(self, transport):
        self.transport = transport

    def send(self, data, addr):
        self.transport.sendto(data, addr)

    def limited(self, addr):
        now = time.monotonic()
        w = self.rate.get(addr)
        if not w or now - w[0] >= 1.0:
            self.rate[addr] = [now, 1]
            return False
        w[1] += 1
        return w[1] > RATE_PER_SEC

    def is_banned(self, ip):
        bad = self.bad.get(ip)
        return bad and bad[1] > time.monotonic()

    def count_bad(self, ip, limit):
        bad = self.bad.setdefault(ip, [0, 0.0])
        bad[0] += 1
        if bad[0] >= limit:
            bad[0], bad[1] = 0, time.monotonic() + BAN_SECONDS
            logging.info("%s: too many wrong codes, ignored for %d s", ip, BAN_SECONDS)

    def datagram_received(self, data, addr):
        if data[:4] != MAGIC:
            return self.relay(data, addr)
        if len(data) < 9 or self.limited(addr) or self.is_banned(addr[0]):
            return
        kind = data[4]
        if kind in (INFO3, SEALED_C):
            if self.accounts is None:
                return
            try:
                return self.on_info3(data, addr) if kind == INFO3 else self.on_sealed(data, addr)
            except (struct.error, IndexError, ValueError):
                return  # a short or odd packet
        if len(data) < 17:
            return
        nonce = data[5:9]
        who = self.invites.check(data[9:17])
        if who is None:
            if kind != BYE:
                self.count_bad(addr[0], BAD_INVITES_BEFORE_BAN)
                self.send(MAGIC + bytes([ERROR]) + nonce + bytes([E_INVITE]), addr)
            return
        body = data[5:9] + data[17:]  # the nonce, then the message's own fields
        try:
            if kind == INFO:
                self.on_info(body, addr)
            elif kind == HOST:
                self.on_host(body, addr)
            elif kind == JOIN:
                self.on_join(body, addr)
            elif kind == BYE:
                self.on_bye(body, addr)
        except struct.error:
            pass  # a short or odd packet

    def on_info(self, body, addr):
        (nonce,) = struct.unpack_from("<I", body)
        players = len(self.by_host) + 2 * len(self.sessions)
        self.send(MAGIC + struct.pack("<BIHHHB", INFO_R, nonce, PROTOCOL, players, len(self.lobbies), len(self.name))
                  + self.name, addr)

    def error(self, nonce, why, addr, gkey):
        if gkey:
            self.send(gkey.seal(struct.pack("<BIB", ERROR, nonce, why)), addr)
        else:
            self.send(MAGIC + struct.pack("<BIB", ERROR, nonce, why), addr)

    def hosted(self, lobby, addr):
        if lobby.gkey:
            self.send(lobby.gkey.seal(struct.pack("<BI", HOSTED, lobby.nonce) + lobby.code.encode()), addr)
        else:
            self.send(MAGIC + struct.pack("<BI", HOSTED, lobby.nonce) + lobby.code.encode(), addr)

    def on_host(self, body, addr, gkey=None):
        nonce, build, lip, lport = struct.unpack_from("<II4sH", body)
        rules, private, can = "", False, False
        if gkey and len(body) > 14:
            rules, at = get_str(body, 14)
            rules = rules[:120]
            private = len(body) > at and bool(body[at] & 1)  # a flags byte after the rules (older games send none)
            can = len(body) > at and bool(body[at] & 2)
        lobby = self.by_host.get(addr)
        if lobby and lobby.nonce == nonce:
            lobby.seen = time.monotonic()
            if lobby.session:  # the PEER answer may have been lost: again
                s = self.sessions.get(lobby.session)
                if s:
                    self.send(s.peer_msg(0), addr)
                    return
        else:
            if lobby:
                self.drop_lobby(lobby)
            if sum(1 for a in self.by_host if a[0] == addr[0]) >= MAX_LOBBIES_PER_IP or len(self.lobbies) > 5000:
                return self.error(nonce, E_FULL, addr, gkey)
            code = "".join(secrets.choice(CODE_LETTERS) for _ in range(4))
            while code in self.lobbies:
                code = "".join(secrets.choice(CODE_LETTERS) for _ in range(4))
            lobby = Lobby(code, addr, nonce, build, (lip, lport), gkey)
            lobby.rules, lobby.private, lobby.can_rollback = rules, private, can
            self.lobbies[code] = lobby
            self.by_host[addr] = lobby
            logging.info("%s %s hosted by %s %s:%d", "private lobby" if private else "lobby", code,
                         gkey.nick if gkey else "", *addr)
        self.hosted(lobby, addr)

    def on_join(self, body, addr, gkey=None):
        nonce, build, code, lip, lport = struct.unpack_from("<II4s4sH", body)
        code = code.decode("ascii", "replace").upper()
        existing = self.by_addr.get(addr)
        if existing and existing[1] == 1 and existing[0].nonces[1] == nonce:  # our answer was lost
            return self.send(existing[0].peer_msg(1), addr)
        lobby = self.lobbies.get(code)
        if not lobby or lobby.session or (lobby.gkey is None) != (gkey is None):
            return self.error(nonce, E_NO_CODE, addr, gkey)
        if lobby.build != build:
            return self.error(nonce, E_VERSION, addr, gkey)
        if len(self.sessions) >= MAX_SESSIONS:
            return self.error(nonce, E_FULL, addr, gkey)
        sid = secrets.randbits(32) | 1
        join_can = len(body) > 18 and bool(body[18] & 2)  # JOIN's flags byte (older games send none)
        s = Session(sid, lobby.addr, addr, lobby.local, (lip, lport), lobby.nonce, nonce, (lobby.gkey, gkey),
                    self.rollback and lobby.can_rollback and join_can, self.classic)
        self.sessions[sid] = s
        self.by_addr[lobby.addr] = (s, 0)
        self.by_addr[addr] = (s, 1)
        lobby.session = sid
        logging.info("lobby %s: %s:%d joined, session %08x", code, addr[0], addr[1], sid)
        self.send(s.peer_msg(0), lobby.addr)
        self.send(s.peer_msg(1), addr)

    def on_bye(self, body, addr):
        (sid,) = struct.unpack_from("<I", body)
        lobby = self.by_host.get(addr)
        if lobby:
            self.drop_lobby(lobby)
        found = self.by_addr.get(addr)
        if found and (sid == 0 or found[0].sid == sid):
            self.drop_session(found[0])

    # ---- protocol 3
    def on_info3(self, data, addr):
        if len(data) < INFO3_SIZE:
            return
        (nonce,) = struct.unpack_from("<I", data, 5)
        players = len(self.by_host) + 2 * len(self.sessions)
        self.send(MAGIC + struct.pack("<BIHHHB", INFO3_R, nonce, 3, players, len(self.lobbies), self.flags()) + self.pub
                  + bytes([len(self.name)]) + self.name + bytes([self.classic, self.flags2()]), addr)

    def flags2(self):
        """INFO3_R's second flags byte (after the classic loading seconds): 1 the MORE menu has something (the
        owner's pages.json gives it rows), 2 the server's own tracks are on (FLAGS2_TRACKS), 4 they play in a random
        order (FLAGS2_RANDOM)"""
        return ((FLAGS2_MORE if self.pages.has_more() else 0) | (FLAGS2_TRACKS if self.tracks_on else 0) |
                (FLAGS2_RANDOM if self.tracks_random else 0))

    def flags(self):
        if self.auth == acc.AUTH_NONE:
            return F_GUESTS | F_PAGES | (F_ROLLBACK if self.rollback else 0)
        f = F_ACCOUNTS | (F_EMAILS if self.accounts and self.accounts.emails() else 0) | (F_CLOSED if self.closed else 0)
        if self.auth in (acc.AUTH_OFFER, acc.AUTH_PASSWORD):
            f |= F_PASSWORDS | (F_PASSWORDS_ONLY if self.auth == acc.AUTH_PASSWORD else 0)
        return f | F_PAGES | (F_ROLLBACK if self.rollback else 0)

    def welcome_msg(self, rid, status, token, role, nick, gkey):
        flag = W_MUST_SET if gkey.must_set else 0
        if status == acc.OK and not flag and self.auth == acc.AUTH_OFFER and gkey.account and gkey.account > 0 \
                and not self.accounts.has_password(gkey.account):
            flag = W_MAY_SET
        return struct.pack("<BIB", WELCOME, rid, status) + (token or bytes(16)) + bytes([role]) + put_str(nick, 40) \
            + put_str(self.welcome, 200) + bytes([flag])

    def on_sealed(self, data, addr):
        if len(data) < 5 + 32 + 12 + 16 + 5:
            return
        cpub = data[5:37]
        gkey = self.gkeys.get(cpub)
        if gkey is None:
            if len(self.gkeys) > 20000:
                return
            shared = self.key.exchange(X25519PublicKey.from_public_bytes(cpub))
            if shared == bytes(32):
                return
            key = hashlib.blake2b(b"FN2S key" + cpub + self.pub, key=shared, digest_size=32).digest()
            gkey = GameKey(key)
        try:
            msg = gkey.aead.decrypt(data[37:49], data[49:], data[:5])
        except Exception:
            return  # not sealed with our key: dropped without a word
        self.gkeys[cpub] = gkey
        gkey.seen = time.monotonic()
        kind = msg[0]
        (rid,) = struct.unpack_from("<I", msg, 1)
        body = msg[5:]
        if kind in (HOST, JOIN, BYE, LIST, PAGE):
            if gkey.account is None or gkey.must_set and kind != BYE:
                return self.error(rid, E_SIGN_IN, addr, gkey)
            if kind == PAGE:
                return self.on_page(rid, body, addr, gkey)
            if kind == LIST:
                return self.on_list(rid, body, addr, gkey)
            body = msg[1:5] + body  # the request id is the v2 nonce
            if kind == HOST:
                return self.on_host(body, addr, gkey)
            if kind == JOIN:
                return self.on_join(body, addr, gkey)
            return self.on_bye(body, addr)
        if kind in (PLAYERS_ASK, ADMIN_ACT, SET_SERVER) and (gkey.account is None or gkey.role < acc.ADMIN):
            return self.send(gkey.seal(struct.pack("<BIBI", RESULT, rid, acc.NOT_ALLOWED, 0)), addr)
        if kind not in (CHECK_EMAIL, REGISTER, NEW_CODE, SIGN_IN, RESUME, PLAYERS_ASK, ADMIN_ACT, SET_SERVER,
                        SIGN_IN_PW, MAIL_CODE, SET_PASSWORD, GUEST):
            return
        if (kind == GUEST) != (self.auth == acc.AUTH_NONE) or gkey.must_set and kind in (PLAYERS_ASK, ADMIN_ACT, SET_SERVER):
            return self.send(gkey.seal(struct.pack("<BIBI", RESULT, rid, acc.NOT_ALLOWED, 0)), addr)
        done = self.answers.get((cpub, rid))
        if done:
            if done[0]:
                self.send(done[0], addr)  # our answer was lost: the same again
            return
        self.answers[(cpub, rid)] = [None, time.monotonic()]
        asyncio.get_running_loop().create_task(self.account_request(kind, rid, body, cpub, gkey, addr))

    def on_page(self, rid, body, addr, gkey):
        pid, at = get_str(body, 0)
        text, at = get_str(body, at)
        stamp, known = "", 0x7F
        if len(body) >= at + 4:
            at += 4  # the game's build
            if len(body) > at:
                stamp, at = get_str(body, at)
            if len(body) >= at + 4:
                (known,) = struct.unpack_from("<I", body, at)
        status, title, say, rows = self.pages.answer(pid, text, gkey, stamp)
        self.send(gkey.seal(self.pages.encode(rid, PAGE_R, status, title, say, rows, known)), addr)

    def on_list(self, rid, body, addr, gkey):
        """the fights waiting (protocol 3, this build), oldest first, as many as fit from the first asked for"""
        build, first = struct.unpack_from("<IB", body)
        waiting = sorted((l for l in self.lobbies.values() if l.gkey and not l.session and l.build == build
                          and l.gkey is not gkey and not l.private), key=lambda l: l.seen_first)
        out, count = b"", 0
        for lobby in waiting[first:]:
            entry = lobby.code.encode() + put_str(lobby.gkey.nick, 40) + put_str(lobby.rules, 120)
            if len(out) + len(entry) > LIST_BYTES:
                break
            out += entry
            count += 1
        head = struct.pack("<BIBBBB", FIGHTS, rid, 0, min(len(waiting), 255), first, count)
        self.send(gkey.seal(head + out), addr)

    async def account_request(self, kind, rid, body, cpub, gkey, addr):
        a, ip = self.accounts, addr[0]
        loop = asyncio.get_running_loop()
        run = lambda f, *args: loop.run_in_executor(self.worker, f, *args)  # noqa: E731
        try:
            if kind == CHECK_EMAIL:
                email, _ = get_str(body, 0)
                status, nick, has_pw = await run(a.check_email, email)
                answer = struct.pack("<BIB", EMAIL_R, rid, status) + put_str(nick, 40) + bytes([1 if has_pw else 0])
            elif kind in (REGISTER, NEW_CODE):
                email, at = get_str(body, 0)
                if kind == REGISTER and self.closed:
                    status, wait = acc.REGISTER_CLOSED, 0
                elif kind == REGISTER:
                    nick, _ = get_str(body, at)
                    status, wait = await run(a.register, email, nick, ip)
                    if status == acc.OK:
                        gkey.registered = await run(a.account_id, email)
                else:
                    status, wait = await run(a.new_code, email)
                answer = struct.pack("<BIBI", RESULT, rid, status, wait)
            elif kind == SIGN_IN:
                email, at = get_str(body, 0)
                code, at = get_str(body, at)
                device, features = body[at:at + 16], body[at + 16] if len(body) > at + 16 else 0
                if self.auth == acc.AUTH_PASSWORD and not features & C_PASSWORDS:
                    status, token, nick, role = acc.NEED_UPDATE, b"", "", 0
                else:
                    status, token, nick, role = await run(a.sign_in, email, code, device, ip)
                if status in (acc.BAD_CODE, acc.LOCKED):
                    self.count_bad(ip, BAD_SIGN_INS_BEFORE_BAN)
                if status == acc.OK:
                    gkey.account, gkey.nick, gkey.role = await run(a.account_id, email), nick, role
                    gkey.must_set = self.auth == acc.AUTH_PASSWORD and not await run(a.has_password, gkey.account)
                answer = self.welcome_msg(rid, status, token, role, nick, gkey)
            elif kind == RESUME:
                token, device, features = body[:16], body[16:32], body[32] if len(body) > 32 else 0
                if len(token) < 16 or len(device) < 16:
                    return
                if self.auth == acc.AUTH_PASSWORD and not features & C_PASSWORDS:
                    status, nick, role, aid = acc.NEED_UPDATE, "", 0, 0
                else:
                    status, nick, role, aid = await run(a.resume, token, device, ip)
                if status == acc.OK:
                    gkey.account, gkey.nick, gkey.role = aid, nick, role
                    gkey.must_set = self.auth == acc.AUTH_PASSWORD and not await run(a.has_password, aid)
                answer = self.welcome_msg(rid, status, b"", role, nick, gkey)
            elif kind == SIGN_IN_PW:
                email, at = get_str(body, 0)
                password, at = get_str(body, at)
                device = body[at:at + 16]
                if len(device) < 16 or not a.passwords():
                    status, token, nick, role = acc.NOT_ALLOWED, b"", "", 0
                else:
                    status, token, nick, role = await run(a.sign_in_password, email, password, device, ip)
                if status in (acc.BAD_PASSWORD, acc.LOCKED):
                    self.count_bad(ip, BAD_SIGN_INS_BEFORE_BAN)
                if status == acc.OK:
                    gkey.account, gkey.nick, gkey.role, gkey.must_set = await run(a.account_id, email), nick, role, False
                answer = self.welcome_msg(rid, status, token, role, nick, gkey)
            elif kind == MAIL_CODE:
                email, _ = get_str(body, 0)
                status, wait = await run(a.mail_one_time, email) if a.passwords() else (acc.NOT_ALLOWED, 0)
                answer = struct.pack("<BIBI", RESULT, rid, status, wait)
            elif kind == SET_PASSWORD:
                email, at = get_str(body, 0)
                otp, at = get_str(body, at)
                password, at = get_str(body, at)
                device = body[at:at + 16]
                if len(device) < 16 or not a.passwords():
                    status, token, nick, role = acc.NOT_ALLOWED, b"", "", 0
                else:
                    mine = gkey.account if gkey.account and gkey.account > 0 else gkey.registered
                    status, token, nick, role = await run(a.set_password, email, otp, password, device, ip, mine)
                if status == acc.BAD_CODE:
                    self.count_bad(ip, BAD_SIGN_INS_BEFORE_BAN)
                if not password and status in (acc.OK, acc.BAD_CODE):  # the code checked alone: no sign-in
                    answer = struct.pack("<BIBI", RESULT, rid, status, 0)
                else:
                    if status == acc.OK:
                        gkey.account, gkey.nick, gkey.role, gkey.must_set = await run(a.account_id, email), nick, role, False
                    answer = self.welcome_msg(rid, status, token, role, nick, gkey)
            elif kind == GUEST:
                nick, at = get_str(body, 0)
                nick = nick.strip()
                taken = {g.nick.lower() for g in self.gkeys.values() if g is not gkey and g.account}
                if not a.nick_ok(nick):
                    status = acc.NICK_BAD
                elif nick.lower() in taken:
                    status = acc.NICK_TAKEN
                else:
                    status = acc.OK
                    if not (gkey.account and gkey.account < 0):
                        self.guests += 1
                        gkey.account = -self.guests
                    gkey.nick, gkey.role = nick, acc.PLAYER
                    logging.info("guest %s from %s", nick, ip)
                answer = self.welcome_msg(rid, status, b"", acc.PLAYER, nick if status == acc.OK else "", gkey)
            elif kind == PLAYERS_ASK:
                (first,) = struct.unpack_from("<H", body)
                total, rows = await run(a.page, first, PLAYERS_PAGE)
                online = {g.account for g in self.gkeys.values() if g.account and time.monotonic() - g.seen < 300}
                out = b""
                for aid, nick, role, banned, _seen in rows:
                    out += struct.pack("<IBB", aid, role, (1 if banned else 0) | (2 if aid in online else 0)) + put_str(nick, 40)
                answer = struct.pack("<BIBHHB", PLAYERS, rid, 0, total, first, len(rows)) + out
            elif kind == ADMIN_ACT:
                target, action = struct.unpack_from("<IB", body)
                reason, _ = get_str(body, 5) if len(body) > 5 else ("", 0)
                status, wait, shown = await run(a.act, gkey.account, gkey.role, target, action, reason)
                if status == acc.OK and action == 1:  # banned: off the server now
                    for g in self.gkeys.values():
                        if g.account == target:
                            g.account = None
                    for lobby in [l for l in self.lobbies.values() if l.gkey and l.gkey.account is None]:
                        self.drop_lobby(lobby)
                answer = struct.pack("<BIBI", RESULT, rid, status, wait) + (put_str(shown, 20) if shown else b"")
            elif kind == SET_SERVER:
                name, at = get_str(body, 0)
                welcome, at = get_str(body, at)
                rollback = body[at] if len(body) > at else 0
                classic = body[at + 1] if len(body) > at + 1 else 0
                tracks = body[at + 2] if len(body) > at + 2 else 0
                order = body[at + 3] if len(body) > at + 3 else 0
                if gkey.role != acc.OWNER:
                    status = acc.NOT_ALLOWED
                else:
                    status = acc.OK
                    if name.strip():
                        self.name = name.strip().encode("utf-8")[:60]
                        await run(a.set_meta, "name", name.strip()[:60])
                    if welcome.strip():
                        self.welcome = "" if welcome.strip() == "-" else welcome.strip()[:200]
                        await run(a.set_meta, "welcome", self.welcome)
                    if rollback in (1, 2):
                        self.rollback = rollback == 2
                        await run(a.set_meta, "rollback", "1" if self.rollback else "0")
                        logging.info("the owner turned rollback %s", "on" if self.rollback else "off")
                    if classic in (1, 2, 3, 4):
                        self.classic = (0, 10, 20, 30)[classic - 1]
                        await run(a.set_meta, "classic_loading", str(self.classic))
                        logging.info("the owner set classic loading to %d s", self.classic)
                    if tracks in (1, 2):
                        self.tracks_on = tracks == 2
                        await run(a.set_meta, "tracks", "1" if self.tracks_on else "0")
                        logging.info("the owner turned the server's tracks %s", "on" if self.tracks_on else "off")
                    if order in (1, 2):
                        self.tracks_random = order == 2
                        await run(a.set_meta, "tracks_random", "1" if self.tracks_random else "0")
                        logging.info("the owner set the server's song order to %s", "random" if self.tracks_random else "A to Z")
                    logging.info("the owner set the server's name %r and welcome %r", self.name.decode("utf-8"), self.welcome)
                answer = struct.pack("<BIBI", RESULT, rid, status, 0)
        except (struct.error, IndexError):
            self.answers.pop((cpub, rid), None)
            return
        except Exception:
            logging.exception("account request %#x failed", kind)
            self.answers.pop((cpub, rid), None)
            return
        sealed = gkey.seal(answer)
        self.answers[(cpub, rid)] = [sealed, time.monotonic()]
        self.send(sealed, addr)

    def relay(self, data, addr):
        found = self.by_addr.get(addr)
        if not found:
            return
        s, side = found
        now = time.monotonic()
        s.seen = now
        dt, s.budget_t = now - s.budget_t, now
        for k in (0, 1):
            s.budget[k] = min(RELAY_BYTES_PER_SEC, s.budget[k] + dt * RELAY_BYTES_PER_SEC)
        if s.budget[side] < len(data):
            return  # over its share: dropped (the game sends again)
        s.budget[side] -= len(data)
        s.relayed[side] += len(data)
        self.send(data, s.addrs[1 - side])

    def drop_lobby(self, lobby):
        self.lobbies.pop(lobby.code, None)
        if self.by_host.get(lobby.addr) is lobby:
            del self.by_host[lobby.addr]

    def drop_session(self, s):
        self.sessions.pop(s.sid, None)
        for a in s.addrs:
            if self.by_addr.get(a, (None,))[0] is s:
                del self.by_addr[a]
        for lobby in list(self.lobbies.values()):
            if lobby.session == s.sid:
                self.drop_lobby(lobby)
        logging.info("session %08x over (relayed %d + %d bytes)", s.sid, *s.relayed)

    async def sweep(self):
        while True:
            await asyncio.sleep(5)
            now = time.monotonic()
            for lobby in [l for l in self.lobbies.values() if not l.session and now - l.seen > LOBBY_TTL]:
                logging.info("lobby %s expired", lobby.code)
                self.drop_lobby(lobby)
            for s in [s for s in self.sessions.values() if now - s.seen > SESSION_TTL]:
                self.drop_session(s)
            self.rate = {a: w for a, w in self.rate.items() if now - w[0] < 2}
            self.gkeys = {k: g for k, g in self.gkeys.items() if now - g.seen < KEY_IDLE}
            self.answers = {k: v for k, v in self.answers.items() if v[0] is None or now - v[1] < 60}
            self.bad = {ip: b for ip, b in self.bad.items() if b[1] > now or b[0] > 0 and now - b[1] < 3600}
            self.invites.reload()


def server_key(state):
    """the server's X25519 key, made at the first start and kept in the state folder"""
    path = os.path.join(state, "server_key")
    try:
        with open(path, "rb") as f:
            return X25519PrivateKey.from_private_bytes(f.read(32))
    except FileNotFoundError:
        key = X25519PrivateKey.generate()
        os.makedirs(state, exist_ok=True)
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "wb") as f:
            f.write(key.private_bytes(serialization.Encoding.Raw, serialization.PrivateFormat.Raw,
                                      serialization.NoEncryption()))
        return key


def open_accounts(args):
    return acc.Accounts(os.path.join(args.state, "accounts.db"), server_name=args.name,
                        support=os.environ.get("FN2_SERVER_SUPPORT", ""),
                        ip_bits=int(os.environ.get("FN2_SERVER_IP_BITS", "16")), auth=getattr(args, "auth", acc.AUTH_CODE))


# Files over HTTP on the same port number (TCP): what is in <state>/www, for the game's launcher to download (its update
# feed, sdk/launcher/core/feed.h: www/updates/latest.json, its signature and the files it names) and for content later.
# Read only, GET and HEAD, a byte range to resume; nothing is served when www is missing. The feed is signed on the
# game maker's PC, so this server cannot change what a launcher accepts.
HTTP_PER_ADDR, HTTP_ALL, HTTP_IDLE = 4, 64, 20


class Files:
    def __init__(self, root):
        self.root = os.path.realpath(root)
        self.open = {}  # ip -> connections
        self.all = 0

    def path(self, url):
        url = url.split("?", 1)[0]
        parts = [p for p in url.split("/") if p]
        if not parts or len(parts) > 4 or any(
                p.startswith(".") or len(p) > 100 or not all(c.isalnum() or c in "._-" for c in p) for p in parts):
            return None
        full = os.path.realpath(os.path.join(self.root, *parts))
        return full if full.startswith(self.root + os.sep) and os.path.isfile(full) else None

    async def client(self, reader, writer):
        ip = (writer.get_extra_info("peername") or ("?",))[0]
        if self.all >= HTTP_ALL or self.open.get(ip, 0) >= HTTP_PER_ADDR:
            writer.close()
            return
        self.all += 1
        self.open[ip] = self.open.get(ip, 0) + 1
        try:
            await asyncio.wait_for(self.answer(reader, writer, ip), HTTP_IDLE * 60)
        except (asyncio.TimeoutError, ConnectionError, OSError, ValueError, asyncio.IncompleteReadError,
                asyncio.LimitOverrunError):
            pass
        finally:
            self.all -= 1
            self.open[ip] -= 1
            if not self.open[ip]:
                del self.open[ip]
            writer.close()

    def tracks(self):
        """www/tracks: the server's own songs (.mp3, .flac, .wav, named as the game's custom tracks folder wants), in
        name order: [(name, full path, size, modified)]"""
        folder = os.path.join(self.root, "tracks")
        out = []
        try:
            names = sorted(os.listdir(folder), key=str.lower)
        except OSError:
            return out
        for name in names:
            full = os.path.join(folder, name)
            if (name.startswith(".") or "/" in name or "\\" in name or len(name.encode("utf-8")) > 200
                    or os.path.splitext(name)[1].lower() not in (".mp3", ".flac", ".wav") or not os.path.isfile(full)):
                continue
            st = os.stat(full)
            out.append((name, full, st.st_size, int(st.st_mtime)))
        return out[:64]

    def tracks_index(self):
        """tracks/index.txt: a line a song, "<number>\t<size>\t<modified>\t<file name>" (UTF-8); the file is
        tracks/<number>"""
        return "".join("%d\t%d\t%d\t%s\n" % (i, size, at, name)
                       for i, (name, _, size, at) in enumerate(self.tracks())).encode("utf-8")

    async def answer(self, reader, writer, ip):
        head = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), HTTP_IDLE)
        if len(head) > 8192:
            return
        lines = head.decode("latin-1").split("\r\n")
        parts = lines[0].split(" ")
        if len(parts) != 3 or parts[0] not in ("GET", "HEAD"):
            return self.status(writer, 405, "Method Not Allowed")
        url = parts[1].split("?", 1)[0]
        if url == "/tracks/index.txt":
            body = self.tracks_index()
            writer.write(("HTTP/1.1 200 OK\r\nContent-Length: %d\r\nContent-Type: text/plain; charset=utf-8\r\n"
                          "Connection: close\r\n\r\n" % len(body)).encode())
            if parts[0] == "GET":
                writer.write(body)
            await writer.drain()
            return
        if url.startswith("/tracks/") and url[8:].isdigit():
            songs = self.tracks()
            n = int(url[8:])
            path = songs[n][1] if n < len(songs) else None
        else:
            path = self.path(parts[1])
        if not path:
            return self.status(writer, 404, "Not Found")
        size = os.path.getsize(path)
        start = 0
        for line in lines[1:]:
            k, _, v = line.partition(":")
            if k.strip().lower() == "range":
                v = v.strip()
                if v.startswith("bytes=") and v.endswith("-") and v[6:-1].isdigit():
                    start = int(v[6:-1])
        if start > size:
            return self.status(writer, 416, "Range Not Satisfiable")
        code = "206 Partial Content" if start else "200 OK"
        extra = "Content-Range: bytes %d-%d/%d\r\n" % (start, size - 1, size) if start else ""
        writer.write(("HTTP/1.1 %s\r\nContent-Length: %d\r\nContent-Type: application/octet-stream\r\n%s"
                      "Accept-Ranges: bytes\r\nConnection: close\r\n\r\n" % (code, size - start, extra)).encode())
        if parts[0] == "GET":
            if start == 0:
                logging.info("http: %s %s", ip, os.path.relpath(path, self.root))
            with open(path, "rb") as f:
                f.seek(start)
                while True:
                    block = f.read(1 << 16)
                    if not block:
                        break
                    writer.write(block)
                    await asyncio.wait_for(writer.drain(), HTTP_IDLE)
        await writer.drain()

    @staticmethod
    def status(writer, code, text):
        writer.write(("HTTP/1.1 %d %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n" % (code, text)).encode())


async def serve(args):
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(message)s")
    invites = Invites(args.invites, args.open)
    if X25519PrivateKey is None:
        logging.warning("the cryptography package is missing: protocol 2 (invite codes) only, no accounts")
        server = Server(args.name, invites)
    else:
        server = Server(args.name, invites, open_accounts(args), server_key(args.state), args.auth,
                        args.register == "closed")
    server.pages = fn2_pages.Pages(args.state, server)
    loop = asyncio.get_running_loop()
    await loop.create_datagram_endpoint(lambda: server, local_addr=(args.bind, args.port))
    www = os.path.join(args.state, "www")
    if os.path.isdir(www):
        files = Files(www)
        await asyncio.start_server(files.client, args.bind, args.port, limit=16384)
        logging.info("files: TCP %s:%d, from %s", args.bind, args.port, www)
    logging.info("%s: UDP %s:%d, protocol 2 %s, protocol 3 %s", args.name, args.bind, args.port,
                 "open to everyone" if args.open else "invite codes from " + args.invites,
                 ("accounts in %s, sign-in: %s, registration %s, email %s" % (
                     args.state, args.auth, args.register, "on" if server.accounts.emails() else "off"))
                 if server.accounts else "off")
    await server.sweep()


def invite_cmd(args):
    codes = load_invites(args.invites)
    if args.action == "new":
        code = "".join(secrets.choice(INVITE_LETTERS) for _ in range(8))
        codes[code] = {"note": args.note or "", "created": time.strftime("%Y-%m-%d %H:%M"), "revoked": False}
        print(code[:4] + "-" + code[4:])
    elif args.action == "list":
        for code, v in sorted(codes.items(), key=lambda kv: kv[1].get("created", "")):
            print("%s-%s  %-8s %s  %s" % (code[:4], code[4:], "REVOKED" if v.get("revoked") else "ok",
                                         v.get("created", ""), v.get("note", "")))
        return
    elif args.action == "revoke":
        code = norm_invite(args.code or "")
        if code not in codes:
            raise SystemExit("no such invite code: %s" % args.code)
        codes[code]["revoked"] = True
        print("revoked %s-%s (%s)" % (code[:4], code[4:], codes[code].get("note", "")))
    os.makedirs(os.path.dirname(os.path.abspath(args.invites)), exist_ok=True)
    tmp = args.invites + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(codes, f, indent=1)
    os.chmod(tmp, 0o640)
    os.replace(tmp, args.invites)


def account_cmd(args):
    a = open_accounts(args)
    roles = {v: k for k, v in acc.ROLE_NAMES.items()}
    try:
        if args.action == "list":
            for email, nick, role, banned, created, seen in a.listing():
                print("%-16s %-6s %-30s joined %s  seen %s%s" % (
                    nick, acc.ROLE_NAMES.get(role, role), email, time.strftime("%Y-%m-%d", time.localtime(created)),
                    time.strftime("%Y-%m-%d %H:%M", time.localtime(seen)) if seen else "never",
                    "  BANNED: " + banned if banned else ""))
            return
        if not args.email:
            raise ValueError("which account? give its email address")
        if args.action == "new":
            if not args.value:
                raise ValueError("new EMAIL NICKNAME")
            code = a.make(args.email, args.value, roles.get(args.role or "player", 0))
            print("made %s; FN code %s (not emailed: give it to them yourself)" % (args.value, acc.show_code(code)))
        elif args.action == "role":
            if args.value not in roles:
                raise ValueError("role: owner, admin or player")
            a.set(args.email, role=roles[args.value])
            print("%s is now %s" % (args.email, args.value))
        elif args.action == "ban":
            a.set(args.email, banned=args.reason or "banned")
            print("banned %s" % args.email)
        elif args.action == "unban":
            a.set(args.email, banned=None)
            print("unbanned %s" % args.email)
        elif args.action == "code":
            print("new FN code for %s: %s (not emailed; their devices sign in again)" % (
                args.email, acc.show_code(a.reset_code(args.email))))
        elif args.action == "remove":
            a.remove(args.email)
            print("removed %s" % args.email)
    except ValueError as e:
        raise SystemExit(str(e))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    state = os.environ.get("FN2_SERVER_STATE", DEFAULT_STATE)
    ap.add_argument("--state", default=state, help="the folder for the server's key, accounts and invite codes")
    ap.add_argument("--invites", default=os.environ.get("FN2_SERVER_INVITES"), help="default: invites.json in --state")
    sub = ap.add_subparsers(dest="cmd")
    ac = sub.add_parser("account", help="player accounts")
    ac.add_argument("action", choices=["list", "new", "role", "ban", "unban", "code", "remove"])
    ac.add_argument("email", nargs="?")
    ac.add_argument("value", nargs="?", help="new: the nickname; role: owner, admin or player")
    ac.add_argument("--role", help="new: the account's role")
    ac.add_argument("--reason", help="ban: why")
    inv = sub.add_parser("invite", help="make, list or revoke invite codes")
    inv.add_argument("action", choices=["new", "list", "revoke"])
    inv.add_argument("code", nargs="?")
    inv.add_argument("--note", help="who the code is for")
    ap.add_argument("--name", default=os.environ.get("FN2_SERVER_NAME", "Fight Night Round 2 server"))
    ap.add_argument("--port", type=int, default=int(os.environ.get("FN2_SERVER_PORT", "41960")))
    ap.add_argument("--bind", default=os.environ.get("FN2_SERVER_BIND", "0.0.0.0"))
    ap.add_argument("--open", action="store_true", default=os.environ.get("FN2_SERVER_OPEN") == "1",
                    help="no invite codes: anyone may use the server")
    ap.add_argument("--auth", choices=acc.AUTH_MODES, default=os.environ.get("FN2_SERVER_AUTH", acc.AUTH_CODE),
                    help="how players sign in: none (a nickname, no accounts), code (email and FN code), offer "
                         "(FN codes, passwords offered), password (email and password; FN code accounts move over)")
    ap.add_argument("--register", choices=["open", "closed"], default=os.environ.get("FN2_SERVER_REGISTER", "open"),
                    help="closed: no new accounts from the game, only ones you make (account new)")
    args = ap.parse_args()
    args.invites = args.invites or os.path.join(args.state, "invites.json")
    if args.cmd == "invite":
        return invite_cmd(args)
    if args.cmd == "account":
        return account_cmd(args)
    asyncio.run(serve(args))


if __name__ == "__main__":
    main()
