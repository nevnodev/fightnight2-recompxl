#!/usr/bin/env python3
"""Tests for fn2_server.py's protocol 3 (accounts, encryption, lobbies): starts a server on 127.0.0.1 with a fresh
state folder and talks to it like the game does. Run: python3 test_server.py"""
import hashlib
import os
import re
import secrets
import socket
import struct
import subprocess
import sys
import tempfile
import time

from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives import serialization

import fn2_accounts as acc

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = 41979
MAGIC = b"FN2S"


def s8(text):
    b = text.encode()
    return bytes([len(b)]) + b


class Game:
    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(3)
        self.sock.bind(("127.0.0.1", 0))
        self.key = X25519PrivateKey.generate()
        self.pub = self.key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
        self.rid = 100
        self.device = secrets.token_bytes(16)
        self.aead = None

    def info(self):
        self.sock.sendto(MAGIC + bytes([9]) + struct.pack("<I", 7) + bytes(96 - 9), ("127.0.0.1", PORT))
        d, _ = self.sock.recvfrom(600)
        assert d[4] == 10, d
        nonce, proto, players, lobbies, flags = struct.unpack_from("<IHHHB", d, 5)
        spub = d[16:48]
        name = d[49:49 + d[48]].decode()
        self.classic = d[49 + d[48]] if len(d) > 49 + d[48] else None  # the classic loading seconds after the name
        self.flags2 = d[50 + d[48]] if len(d) > 50 + d[48] else None   # then 1 a MORE menu, 2 the server's tracks
        shared = self.key.exchange(X25519PublicKey.from_public_bytes(spub))
        self.aead = ChaCha20Poly1305(hashlib.blake2b(b"FN2S key" + self.pub + spub, key=shared, digest_size=32).digest())
        return proto, flags, name

    def ask(self, kind, body, expect=None):
        self.rid += 1
        head = MAGIC + bytes([0x20])
        nonce = secrets.token_bytes(12)
        msg = bytes([kind]) + struct.pack("<I", self.rid) + body
        self.sock.sendto(head + self.pub + nonce + self.aead.encrypt(nonce, msg, head), ("127.0.0.1", PORT))
        return self.recv(expect)

    def recv(self, expect=None):
        while True:
            d, _ = self.sock.recvfrom(600)
            assert d[:5] == MAGIC + bytes([0x21]), d
            m = self.aead.decrypt(d[5:17], d[17:], d[:5])
            if expect is None or m[0] == expect:
                return m



def page(game, pid, text="", stamp=""):
    """a server page: (status, title, say, [(label, say, kind, arg)])"""
    st = game.ask(0x24, s8(pid) + s8(text) + struct.pack("<I", 2) + s8(stamp) + struct.pack("<I", 0x7F), 0x25)
    at = 6

    def s16():
        nonlocal at
        n = st[at] | st[at + 1] << 8
        out = st[at + 2:at + 2 + n].decode()
        at += 2 + n
        return out
    title, say = s16(), s16()
    count = st[at]
    at += 1
    rows = []
    for _ in range(count):
        label, rsay = s16(), s16()
        kind = st[at]
        at += 1
        rows.append((label, rsay, kind, s16()))
    return st[5], title, say, rows

def outbox_code(path, email):
    text = open(path, encoding="utf-8").read()
    mails = [m for m in text.split("\n.\n") if ("To: %s\n" % email) in m]
    return acc.norm_code(re.search(r"Your FN code: (\S+)", mails[-1]).group(1))


def outbox_otp(path, email):
    text = open(path, encoding="utf-8").read()
    mails = [m for m in text.split("\n.\n") if ("To: %s\n" % email) in m]
    return re.search(r"Your code: (\d{3}) (\d{3})", mails[-1]).expand(r"\1\2")


def start(state, port, *extra, mail=True):
    env = dict(os.environ, FN2_MAIL="log", FN2_MAIL_OUTBOX=os.path.join(state, "outbox.txt") if mail else "")
    srv = subprocess.Popen([sys.executable, os.path.join(HERE, "fn2_server.py"), "--name", "Test", "--port", str(port),
                            "--bind", "127.0.0.1", "--state", state] + list(extra), env=env)
    time.sleep(1.5)
    return srv, env


def welcome_flag(st):
    n = st[23]
    return st[24 + n + 1 + st[24 + n]]


def passwords():
    """password mode: an FN code account moves over, a new player, a forgotten password, an old game refused"""
    global PORT
    PORT += 1
    state = tempfile.mkdtemp()
    outbox = os.path.join(state, "outbox.txt")
    env = dict(os.environ, FN2_MAIL="log")
    out = subprocess.run([sys.executable, os.path.join(HERE, "fn2_server.py"), "--state", state, "account", "new",
                          "nev@example.com", "NevEd"], capture_output=True, text=True, env=env).stdout
    code = acc.norm_code(re.search(r"FN code (\S+)", out).group(1))
    srv, env = start(state, PORT, "--auth", "password")
    try:
        g = Game()
        assert g.info()[1] == 1 | 2 | 4 | 8 | 64
        st = g.ask(0x10, s8("nev@example.com"), 0x11)
        assert st[5] == acc.OK and st[-1] == 0, st  # no password yet
        st = g.ask(0x15, s8("nev@example.com") + s8(code) + g.device, 0x16)  # an older game: no features byte
        assert st[5] == acc.NEED_UPDATE, st
        st = g.ask(0x15, s8("nev@example.com") + s8(code) + g.device + bytes([1]), 0x16)
        assert st[5] == acc.OK and welcome_flag(st) == 1, st  # signed in, a password to set first
        st = g.ask(0x18, struct.pack("<IB", 2, 0))
        assert st[0] == 7 and st[5] == 6, st  # nothing else until then
        st = g.ask(0x22, s8("nev@example.com") + s8("") + s8("hunter22!") + g.device, 0x16)
        assert st[5] == acc.BAD_CODE, st  # this server emails: a code needed
        st = g.ask(0x1F, s8("nev@example.com"), 0x13)
        assert st[5] == acc.OK, st
        otp = outbox_otp(outbox, "nev@example.com")
        bad = "000000" if otp != "000000" else "111111"
        st = g.ask(0x22, s8("nev@example.com") + s8(bad) + s8("") + g.device, 0x13)
        assert st[5] == acc.BAD_CODE, st  # the code checked alone: wrong
        st = g.ask(0x22, s8("nev@example.com") + s8(otp[:3] + " " + otp[3:]) + s8("") + g.device, 0x13)
        assert st[5] == acc.OK, st  # right, and nothing changed: no sign-in yet
        st = g.ask(0x22, s8("nev@example.com") + s8(otp) + s8("short") + g.device, 0x16)
        assert st[5] == acc.PASSWORD_WEAK, st
        st = g.ask(0x22, s8("nev@example.com") + s8(otp[:3] + " " + otp[3:]) + s8("hunter22!") + g.device, 0x16)
        assert st[5] == acc.OK and welcome_flag(st) == 0, st
        st = g.ask(0x18, struct.pack("<IB", 2, 0), 0x19)
        assert st[5] == 0, st
        st = g.ask(0x10, s8("nev@example.com"), 0x11)
        assert st[-1] == 1, st
        g2 = Game()
        g2.info()
        st = g2.ask(0x15, s8("nev@example.com") + s8(code) + g2.device + bytes([1]), 0x16)
        assert st[5] == acc.BAD_CODE, st  # the FN code no longer works
        st = g2.ask(0x1E, s8("nev@example.com") + s8("wrong-pass") + g2.device, 0x16)
        assert st[5] == acc.BAD_PASSWORD, st
        st = g2.ask(0x1E, s8("nev@example.com") + s8("hunter22!") + g2.device, 0x16)
        assert st[5] == acc.OK and st[24:29] == b"NevEd", st
        token = st[6:22]
        g3 = Game()
        g3.device = g2.device
        g3.info()
        st = g3.ask(0x17, token + g3.device + bytes([1]), 0x16)
        assert st[5] == acc.OK and welcome_flag(st) == 0, st
        # a new player: a one-time code by email, then a password
        st = g3.ask(0x12, s8("sam@example.com") + s8("Sam"), 0x13)
        assert st[5] == acc.OK, st
        assert "FN code" not in open(outbox).read().split("sam@example.com")[-1]
        otp = outbox_otp(outbox, "sam@example.com")
        st = g3.ask(0x22, s8("sam@example.com") + s8("000000" if otp != "000000" else "111111") + s8("password1")
                    + g3.device, 0x16)
        assert st[5] == acc.BAD_CODE, st
        st = g3.ask(0x22, s8("sam@example.com") + s8(otp) + s8("password1") + g3.device, 0x16)
        assert st[5] == acc.OK and st[24:27] == b"Sam", st
        # forgotten: another code (not too often), then a new password
        st = g3.ask(0x1F, s8("sam@example.com"), 0x13)
        assert st[5] == acc.EMAIL_SOON, st
        print("passwords OK")
    finally:
        srv.terminate()
        srv.wait()
    # the same accounts, a server that sends no email, with no new players from the game
    PORT += 1
    srv, env = start(state, PORT, "--auth", "password", "--register", "closed", mail=False)
    try:
        g = Game()
        assert g.info()[1] == 1 | 4 | 8 | 32 | 64
        st = g.ask(0x12, s8("new@example.com") + s8("Newbie"), 0x13)
        assert st[5] == acc.REGISTER_CLOSED, st
        st = g.ask(0x1E, s8("sam@example.com") + s8("password1") + g.device, 0x16)
        assert st[5] == acc.OK, st
        print("no email, closed OK")
    finally:
        srv.terminate()
        srv.wait()
    # offer mode with no email: a new player sets a password at once; an FN code player may set one
    PORT += 1
    state = tempfile.mkdtemp()
    srv, env = start(state, PORT, "--auth", "offer", mail=False)
    try:
        g = Game()
        assert g.info()[1] == 1 | 4 | 64
        st = g.ask(0x12, s8("kid@example.com") + s8("Kid"), 0x13)
        assert st[5] == acc.OK, st
        other = Game()
        other.info()
        st = other.ask(0x22, s8("kid@example.com") + s8("") + s8("password9") + other.device, 0x16)
        assert st[5] == acc.BAD_CODE, st  # not the game that registered it
        st = g.ask(0x22, s8("kid@example.com") + s8("") + s8("password9") + g.device, 0x16)
        assert st[5] == acc.OK, st
        st = g.ask(0x22, s8("kid@example.com") + s8("") + s8("password0") + g.device, 0x16)
        assert st[5] == acc.BAD_CODE, st  # once only, without a code
        out = subprocess.run([sys.executable, os.path.join(HERE, "fn2_server.py"), "--state", state, "account", "new",
                              "old@example.com", "Oldie"], capture_output=True, text=True, env=env).stdout
        old = acc.norm_code(re.search(r"FN code (\S+)", out).group(1))
        st = other.ask(0x15, s8("old@example.com") + s8(old) + other.device, 0x16)  # an older game is fine here
        assert st[5] == acc.OK and welcome_flag(st) == 2, st
        print("offer OK")
    finally:
        srv.terminate()
        srv.wait()
    # no accounts: a nickname only
    PORT += 1
    srv, env = start(tempfile.mkdtemp(), PORT, "--auth", "none", mail=False)
    try:
        g, h = Game(), Game()
        assert g.info()[1] == 16 | 64 and h.info()
        st = g.ask(0x10, s8("x@example.com"), 0x13)
        assert st[5] == acc.NOT_ALLOWED, st
        st = g.ask(0x23, s8("Rocky"), 0x16)
        assert st[5] == acc.OK and st[24:29] == b"Rocky", st
        st = h.ask(0x23, s8("rocky"), 0x16)
        assert st[5] == acc.NICK_TAKEN, st
        st = h.ask(0x23, s8("Apollo"), 0x16)
        assert st[5] == acc.OK, st
        st = g.ask(3, struct.pack("<I4sH", 2, bytes([192, 168, 1, 5]), 3658) + s8("3 ROUNDS"), 4)
        lobby = st[5:9]
        st = h.ask(5, struct.pack("<I4s4sH", 2, lobby, bytes([192, 168, 1, 6]), 3658), 6)
        assert st[23:28] == b"Rocky", st
        print("guests OK")
    finally:
        srv.terminate()
        srv.wait()


def main():
    assert acc.same_area("10.1.2.3", "10.1.200.9", 16) and not acc.same_area("10.1.2.3", "10.2.2.3", 16)
    a = acc.Accounts(":memory:" if False else os.path.join(tempfile.mkdtemp(), "a.db"))
    assert a.nick_ok("Iron Mike") and a.nick_ok("Knight_99") and a.nick_ok("Spicy G")
    assert not a.nick_ok("n1gg3r king") and not a.nick_ok("big spic") and not a.nick_ok(" x") and not a.nick_ok("ab")

    state = tempfile.mkdtemp()
    outbox = os.path.join(state, "outbox.txt")
    env = dict(os.environ, FN2_MAIL="log", FN2_MAIL_OUTBOX=outbox, FN2_SERVER_SUPPORT="support@example.com")
    srv = subprocess.Popen([sys.executable, os.path.join(HERE, "fn2_server.py"), "--name", "Test", "--port", str(PORT),
                            "--bind", "127.0.0.1", "--state", state], env=env)
    try:
        time.sleep(1.5)
        g = Game()
        assert g.info() == (3, 3 | 64, "Test")  # accounts, emails, pages (the test outbox)
        st = g.ask(0x10, s8("Nev@Example.com"))
        assert st[5] == acc.NO_ACCOUNT, st
        st = g.ask(0x12, s8("nev@example.com") + s8("NevEd"))
        assert st[5] == acc.OK, st
        code = outbox_code(outbox, "nev@example.com")
        assert "support@example.com" in open(outbox).read()
        st = g.ask(0x10, s8("NEV@example.com"))
        assert st[5] == acc.OK and st[7:7 + st[6]] == b"NevEd", st
        st = g.ask(0x12, s8("other@example.com") + s8("Other"))
        assert st[5] == acc.REGISTER_SOON and struct.unpack_from("<I", st, 6)[0] > 4 * 3600, st
        st = g.ask(0x14, s8("nev@example.com"))
        assert st[5] == acc.EMAIL_SOON, st
        # not signed in: no hosting
        st = g.ask(3, struct.pack("<I4sH", 2, bytes(4), 1))
        assert st[0] == 7 and st[5] == 6, st
        st = g.ask(0x15, s8("nev@example.com") + s8("AAAA2222") + g.device, 0x16)
        assert st[5] == acc.BAD_CODE, st
        st = g.ask(0x15, s8("nev@example.com") + s8(code[:4] + "-" + code[4:]) + g.device, 0x16)
        assert st[5] == acc.OK and st[22] == 0 and st[24:24 + st[23]] == b"NevEd", st
        token = st[6:22]
        # a new run of the game: the login pass alone
        g2 = Game()
        g2.device = g.device
        g2.info()
        st = g2.ask(0x17, token + g2.device, 0x16)
        assert st[5] == acc.OK, st
        # another device with the same pass: FN code again (and the pass is gone)
        g3 = Game()
        g3.info()
        st = g3.ask(0x17, token + g3.device, 0x16)
        assert st[5] == acc.SIGN_IN_AGAIN, st
        st = g2.ask(0x17, token + g2.device, 0x16)
        assert st[5] == acc.SIGN_IN_AGAIN, st
        # a second player made by hand (the owner's command line), then host and join
        out = subprocess.run([sys.executable, os.path.join(HERE, "fn2_server.py"), "--state", state, "account", "new",
                              "sam@example.com", "Sam"], capture_output=True, text=True, env=env).stdout
        sam_code = acc.norm_code(re.search(r"FN code (\S+)", out).group(1))
        st = g3.ask(0x15, s8("sam@example.com") + s8(sam_code) + g3.device, 0x16)
        assert st[5] == acc.OK, st
        st = g.ask(3, struct.pack("<I4sH", 2, bytes([192, 168, 1, 5]), 3658) + s8("3 ROUNDS OF 1 MINUTE"), 4)
        lobby = st[5:9]
        st = g3.ask(0x18, struct.pack("<IB", 2, 0), 0x19)  # the join list: NevEd's fight
        assert st[5:9] == bytes([0, 1, 0, 1]) and st[9:13] == lobby and st[14:19] == b"NevEd", st
        assert st[20:40] == b"3 ROUNDS OF 1 MINUTE", st
        st = g.ask(0x18, struct.pack("<IB", 2, 0), 0x19)  # (not your own)
        assert st[6] == 0, st
        st = g3.ask(5, struct.pack("<I4s4sH", 2, lobby, bytes([192, 168, 1, 6]), 3658), 6)
        assert st[22] == 5 and st[23:28] == b"NevEd" and st[28] == 0 and st[29] == 0, st  # flags: no rollback; no hold
        st = g.recv(6)
        assert st[23:26] == b"Sam" and st[26] == 0, st
        # server pages: the MORE menu (who is online), the start page (nothing), an unknown page
        status, title, say, rows = page(g, "")
        assert status == 0 and title == "MORE" and rows[-1][0] == "ONLINE NOW", (status, title, rows)
        status, title, say, rows = page(g, rows[-1][3])
        assert status == 0 and "NevEd" in say, say
        assert page(g, "@start")[3] == []
        assert page(g, "no-such-page")[0] == 1
        print("pages OK")
        # a private fight: not in the join list, joined by its code
        st = g.ask(3, struct.pack("<I4sH", 2, bytes([192, 168, 1, 5]), 3658) + s8("HARD HITS") + bytes([1]), 4)
        private = st[5:9]
        st = g3.ask(0x18, struct.pack("<IB", 2, 0), 0x19)
        assert st[6] == 0, st
        st = g3.ask(5, struct.pack("<I4s4sH", 2, private, bytes([192, 168, 1, 6]), 3658), 6)
        assert st[22] == 5 and st[23:28] == b"NevEd", st
        g.recv(6)
        # banned: no sign-in
        subprocess.run([sys.executable, os.path.join(HERE, "fn2_server.py"), "--state", state, "account", "ban",
                        "sam@example.com"], check=True, capture_output=True, env=env)
        g4 = Game()
        g4.info()
        st = g4.ask(0x15, s8("sam@example.com") + s8(sam_code) + g4.device, 0x16)
        assert st[5] == acc.BANNED, st
        # a sealed message under someone else's key is dropped silently
        bad = MAGIC + bytes([0x20]) + g4.pub + bytes(12) + bytes(40)
        g4.sock.sendto(bad, ("127.0.0.1", PORT))
        g4.sock.settimeout(1)
        try:
            g4.sock.recvfrom(600)
            raise AssertionError("answered a forged message")
        except socket.timeout:
            pass
        # the owner, from the game: the player list, an unban, the server's name and welcome
        subprocess.run([sys.executable, os.path.join(HERE, "fn2_server.py"), "--state", state, "account", "role",
                        "nev@example.com", "owner"], check=True, capture_output=True, env=env)
        st = g3.ask(0x1A, struct.pack("<H", 0), 0x13)  # a player may not
        assert st[5] == acc.NOT_ALLOWED, st
        g5 = Game()
        g5.info()
        st = g5.ask(0x15, s8("nev@example.com") + s8(code) + g5.device, 0x16)
        assert st[5] == acc.OK and st[22] == 2, st
        st = g5.ask(0x1A, struct.pack("<H", 0), 0x1B)
        total, first, count = struct.unpack_from("<HHB", st, 6)
        assert (total, first, count) == (2, 0, 2), st
        at, players = 11, {}
        for _ in range(count):
            aid, role, flags = struct.unpack_from("<IBB", st, at)
            n = st[at + 6]
            players[st[at + 7:at + 7 + n].decode()] = (aid, role, flags)
            at += 7 + n
        assert players["Sam"][2] & 1 and players["NevEd"][1] == 2, players
        st = g5.ask(0x1C, struct.pack("<IB", players["NevEd"][0], 1) + s8("x"), 0x13)  # not yourself
        assert st[5] == acc.NOT_ALLOWED, st
        st = g5.ask(0x1C, struct.pack("<IB", players["Sam"][0], 2) + s8(""), 0x13)  # unban
        assert st[5] == acc.OK, st
        st = g5.ask(0x1C, struct.pack("<IB", players["Sam"][0], 6) + s8(""), 0x13)  # a new code, shown
        assert st[5] == acc.OK and st[10] == 9, st
        sam_code = st[11:20].decode()
        st = g4.ask(0x15, s8("sam@example.com") + s8(sam_code) + g4.device, 0x16)
        assert st[5] == acc.OK, st
        st = g5.ask(0x1D, s8("Nev's Ring") + s8("Welcome to the ring!"), 0x13)
        assert st[5] == acc.OK, st
        assert Game().info()[2] == "Nev's Ring"
        assert not Game().info()[1] & 128  # rollback: off until the owner turns it on
        st = g5.ask(0x1D, s8("") + s8("") + bytes([2]), 0x13)
        assert st[5] == acc.OK and Game().info()[1] & 128, st
        st = g5.ask(3, struct.pack("<I4sH", 2, bytes([192, 168, 1, 7]), 3658) + s8("RB") + bytes([2]), 4)
        st = g4.ask(5, struct.pack("<I4s4sH", 2, st[5:9], bytes([192, 168, 1, 8]), 3658) + bytes([2]), 6)
        assert st[23 + st[22]] == 1, st  # both can rewind: rollback
        st = g5.recv(6)
        assert st[23 + st[22]] == 1, st
        st = g.ask(3, struct.pack("<I4sH", 2, bytes([192, 168, 1, 9]), 3658) + s8("RB2") + bytes([2]), 4)
        st = g3.ask(5, struct.pack("<I4s4sH", 2, st[5:9], bytes([192, 168, 1, 10]), 3658), 6)
        assert st[23 + st[22]] == 0, st  # a joiner that cannot rewind (the Mac): lockstep for both
        st = g.recv(6)
        assert st[23 + st[22]] == 0, st
        st = g4.ask(0x1D, s8("") + s8("") + bytes([1]), 0x13)  # a player cannot
        assert st[5] == acc.NOT_ALLOWED and Game().info()[1] & 128, st
        st = g5.ask(0x1D, s8("") + s8("") + bytes([1]), 0x13)
        assert st[5] == acc.OK and not Game().info()[1] & 128 and Game().info()[2] == "Nev's Ring", st
        # a fight now: classic loading (the owner's hold of the loading screen, told to both in PEER after the flags)
        g7 = Game()
        g7.info()
        assert g7.classic == 0, g7.classic
        st = g4.ask(0x1D, s8("") + s8("") + bytes([0, 3]), 0x13)  # a player cannot
        assert st[5] == acc.NOT_ALLOWED, st
        st = g5.ask(0x1D, s8("") + s8("") + bytes([0, 3]), 0x13)  # 20 s, rollback unchanged
        assert st[5] == acc.OK and not Game().info()[1] & 128, st
        g7.info()
        assert g7.classic == 20, g7.classic
        st = g5.ask(3, struct.pack("<I4sH", 2, bytes([192, 168, 1, 11]), 3658) + s8("CL"), 4)
        st = g4.ask(5, struct.pack("<I4s4sH", 2, st[5:9], bytes([192, 168, 1, 12]), 3658), 6)
        assert st[23 + st[22]] == 0 and st[24 + st[22]] == 20, st  # no rollback, 20 s
        st = g5.recv(6)
        assert st[23 + st[22]] == 0 and st[24 + st[22]] == 20, st
        st = g5.ask(0x1D, s8("") + s8("") + bytes([0, 1]), 0x13)  # off again
        g7.info()
        assert st[5] == acc.OK and g7.classic == 0, (st, g7.classic)
        assert g7.flags2 == 4, g7.flags2  # no pages.json: no MORE menu; tracks off; random order by default
        st = g4.ask(0x1D, s8("") + s8("") + bytes([0, 0, 2]), 0x13)  # a player cannot turn the tracks on
        assert st[5] == acc.NOT_ALLOWED, st
        st = g5.ask(0x1D, s8("") + s8("") + bytes([0, 0, 2]), 0x13)
        g7.info()
        assert st[5] == acc.OK and g7.flags2 == 6 and g7.classic == 0, (st, g7.flags2)
        st = g5.ask(0x1D, s8("") + s8("") + bytes([0, 0, 1, 1]), 0x13)  # tracks off, A to Z
        g7.info()
        assert st[5] == acc.OK and g7.flags2 == 0, (st, g7.flags2)
        st = g5.ask(0x1D, s8("") + s8("") + bytes([0, 0, 0, 2]), 0x13)  # random again, tracks unchanged
        g7.info()
        assert st[5] == acc.OK and g7.flags2 == 4, (st, g7.flags2)
        g6 = Game()
        g6.device = g4.device
        g6.info()
        st = g6.ask(0x15, s8("sam@example.com") + s8(sam_code) + g6.device, 0x16)
        n = st[23]
        assert st[24 + n + 1:-1].decode() == "Welcome to the ring!", st
    finally:
        srv.terminate()
        srv.wait()
    passwords()
    tracks_files()
    print("ALL OK")


def tracks_files():
    """www/tracks: its list (tracks/index.txt) and its songs by number, names with spaces too"""
    import tempfile
    from fn2_server import Files
    with tempfile.TemporaryDirectory() as root:
        files = Files(root)
        assert files.tracks_index() == b""
        os.makedirs(os.path.join(root, "tracks"))
        for name, data in (("My Song.mp3", b"x" * 10), ("My Song.load1.mp3", b"y" * 3), ("notes.txt", b"z"),
                           (".hidden.mp3", b"h")):
            with open(os.path.join(root, "tracks", name), "wb") as f:
                f.write(data)
        lines = files.tracks_index().decode().splitlines()
        assert [l.split("\t")[3] for l in lines] == ["My Song.load1.mp3", "My Song.mp3"], lines
        assert lines[1].split("\t")[:2] == ["1", "10"], lines
    print("tracks OK")


if __name__ == "__main__":
    main()
