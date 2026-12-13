#!/usr/bin/env python3
"""Fight Night Round 2 (recomp) online server: lobby codes, UDP hole punching and a relay fallback.

One file, Python 3.8+ standard library only. Anyone can run one; the game asks the player for a server's address.

  python3 fn2_server.py --name "My Server" [--port 41960] [--bind 0.0.0.0] [--invites FILE] [--open]
  python3 fn2_server.py invite new [--note "who it is for"] | list | revoke CODE   (the invite codes)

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
import json
import logging
import os
import secrets
import socket
import struct
import time

MAGIC = b"FN2S"
PROTOCOL = 2
INFO, INFO_R, HOST, HOSTED, JOIN, PEER, ERROR, BYE = range(1, 9)
E_NO_CODE, E_VERSION, E_FULL, E_RATE, E_INVITE = 1, 2, 3, 4, 5
INVITE_LETTERS = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"  # no I, O, 0 or 1
BAD_INVITES_BEFORE_BAN = 10
BAN_SECONDS = 600
DEFAULT_INVITES = "/var/lib/fn2-server/invites.json"

CODE_LETTERS = "ABCDEFGHJKLMNPQRSTUVWXYZ"  # no I or O (1 and 0)
LOBBY_TTL = 15.0         # a host not heard from for this long is gone
SESSION_TTL = 60.0       # a session with no packets either way for this long is over
MAX_LOBBIES_PER_IP = 4
MAX_SESSIONS = 500
RATE_PER_SEC = 40        # server messages a second from one address (relayed packets are not counted)
RELAY_BYTES_PER_SEC = 64 * 1024  # each side of a relayed session; a fight sends ~10 KB/s


def ip4(addr):
    return socket.inet_aton(addr)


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
    def __init__(self, code, addr, nonce, build, local):
        self.code, self.addr, self.nonce, self.build, self.local = code, addr, nonce, build, local
        self.seen = time.monotonic()
        self.session = None


class Session:
    def __init__(self, sid, host, joiner, host_local, joiner_local, host_nonce, join_nonce):
        self.sid = sid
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
        return MAGIC + struct.pack("<BIIB4sH4sH", PEER, self.nonces[side], self.sid, side,
                                   ip4(pub_ip), pub_port, loc_ip, loc_port)


class Server(asyncio.DatagramProtocol):
    def __init__(self, name, invites):
        self.name = name.encode("utf-8")[:60]
        self.invites = invites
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

    def datagram_received(self, data, addr):
        if data[:4] != MAGIC:
            return self.relay(data, addr)
        if len(data) < 17 or self.limited(addr):
            return
        bad = self.bad.get(addr[0])
        if bad and bad[1] > time.monotonic():
            return  # too many wrong invite codes: ignored for a while
        kind = data[4]
        nonce = data[5:9]
        who = self.invites.check(data[9:17])
        if who is None:
            if kind != BYE:
                bad = self.bad.setdefault(addr[0], [0, 0.0])
                bad[0] += 1
                if bad[0] >= BAD_INVITES_BEFORE_BAN:
                    bad[0], bad[1] = 0, time.monotonic() + BAN_SECONDS
                    logging.info("%s: too many wrong invite codes, ignored for %d s", addr[0], BAN_SECONDS)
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

    def on_host(self, body, addr):
        nonce, build, lip, lport = struct.unpack_from("<II4sH", body)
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
                return self.send(MAGIC + struct.pack("<BIB", ERROR, nonce, E_FULL), addr)
            code = "".join(secrets.choice(CODE_LETTERS) for _ in range(4))
            while code in self.lobbies:
                code = "".join(secrets.choice(CODE_LETTERS) for _ in range(4))
            lobby = Lobby(code, addr, nonce, build, (lip, lport))
            self.lobbies[code] = lobby
            self.by_host[addr] = lobby
            logging.info("lobby %s hosted by %s:%d", code, *addr)
        self.send(MAGIC + struct.pack("<BI", HOSTED, nonce) + lobby.code.encode(), addr)

    def on_join(self, body, addr):
        nonce, build, code, lip, lport = struct.unpack_from("<II4s4sH", body)
        code = code.decode("ascii", "replace").upper()
        existing = self.by_addr.get(addr)
        if existing and existing[1] == 1 and existing[0].nonces[1] == nonce:  # our answer was lost
            return self.send(existing[0].peer_msg(1), addr)
        lobby = self.lobbies.get(code)
        if not lobby or lobby.session:
            return self.send(MAGIC + struct.pack("<BIB", ERROR, nonce, E_NO_CODE), addr)
        if lobby.build != build:
            return self.send(MAGIC + struct.pack("<BIB", ERROR, nonce, E_VERSION), addr)
        if len(self.sessions) >= MAX_SESSIONS:
            return self.send(MAGIC + struct.pack("<BIB", ERROR, nonce, E_FULL), addr)
        sid = secrets.randbits(32) | 1
        s = Session(sid, lobby.addr, addr, lobby.local, (lip, lport), lobby.nonce, nonce)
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
            self.bad = {ip: b for ip, b in self.bad.items() if b[1] > now or b[0] > 0 and now - b[1] < 3600}
            self.invites.reload()


async def serve(args):
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(message)s")
    invites = Invites(args.invites, args.open)
    server = Server(args.name, invites)
    loop = asyncio.get_running_loop()
    await loop.create_datagram_endpoint(lambda: server, local_addr=(args.bind, args.port))
    logging.info("%s: UDP %s:%d, %s", args.name, args.bind, args.port,
                 "open to everyone" if args.open else "invite codes from " + args.invites)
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


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--invites", default=os.environ.get("FN2_SERVER_INVITES", DEFAULT_INVITES))
    sub = ap.add_subparsers(dest="cmd")
    inv = sub.add_parser("invite", help="make, list or revoke invite codes")
    inv.add_argument("action", choices=["new", "list", "revoke"])
    inv.add_argument("code", nargs="?")
    inv.add_argument("--note", help="who the code is for")
    ap.add_argument("--name", default=os.environ.get("FN2_SERVER_NAME", "Fight Night Round 2 server"))
    ap.add_argument("--port", type=int, default=int(os.environ.get("FN2_SERVER_PORT", "41960")))
    ap.add_argument("--bind", default=os.environ.get("FN2_SERVER_BIND", "0.0.0.0"))
    ap.add_argument("--open", action="store_true", default=os.environ.get("FN2_SERVER_OPEN") == "1",
                    help="no invite codes: anyone may use the server")
    args = ap.parse_args()
    if args.cmd == "invite":
        return invite_cmd(args)
    asyncio.run(serve(args))


if __name__ == "__main__":
    main()
