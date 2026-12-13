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


def outbox_code(path, email):
    text = open(path, encoding="utf-8").read()
    mails = [m for m in text.split("\n.\n") if ("To: %s\n" % email) in m]
    return acc.norm_code(re.search(r"Your FN code: (\S+)", mails[-1]).group(1))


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
        assert g.info() == (3, 1, "Test")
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
        assert st[22] == 5 and st[23:28] == b"NevEd", st
        st = g.recv(6)
        assert st[23:26] == b"Sam", st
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
        g6 = Game()
        g6.device = g4.device
        g6.info()
        st = g6.ask(0x15, s8("sam@example.com") + s8(sam_code) + g6.device, 0x16)
        n = st[23]
        assert st[24 + n + 1:].decode() == "Welcome to the ring!", st
        print("ALL OK")
    finally:
        srv.terminate()
        srv.wait()


if __name__ == "__main__":
    main()
