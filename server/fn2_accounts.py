"""Player accounts for fn2_server.py: email, nickname and an FN code (the account's secret, sent by email), or a
password, as the server's owner chooses (--auth: code, offer or password; none has no accounts at all).

Passwords (offer, password): a new player confirms their email with a six-digit one-time code the server emails, then
chooses a password; a forgotten password is replaced the same way. On a server that sends no email, the password is
set straight after registering. Accounts made with FN codes keep them until their player sets a password (in password
mode they must, at their next sign-in); from then on the FN code no longer works. A new FN code (the owner's command
line, an admin, a lost code) clears the password, so its player sets one again. Passwords are kept as scrypt hashes.

A player registers with an email address and a nickname; the server emails them an FN code (eight letters and digits,
written XXXX-XXXX). Signing in takes the email and the FN code. The server then gives the game a login pass, which it
keeps: later visits sign in with that alone, unless the game's device ID differs from the one the pass was made for or
the player's address is far from the one they were last seen on (another /16 by default), when the FN code is asked
for again.

The server keeps no FN code or login pass as such, only keyed hashes of them, so a lost FN code is replaced by a new
one (emailed), never resent. Everything lives in one SQLite file beside the server's other state.
"""
import hashlib
import hmac
import ipaddress
import logging
import os
import re
import secrets
import smtplib
import sqlite3
import ssl
import time
import unicodedata
from email.message import EmailMessage

CODE_LETTERS = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"  # no I, O, 0 or 1
PLAYER, ADMIN, OWNER = 0, 1, 2
ROLE_NAMES = {PLAYER: "player", ADMIN: "admin", OWNER: "owner"}

REGISTER_EVERY = 5 * 3600     # one new account per address this often
EMAIL_EVERY = 20 * 60         # one code email per email address this often
BAD_CODES_BEFORE_LOCK = 8     # wrong FN codes for one account before it is locked for a while
LOCK_SECONDS = 900

EMAIL_RE = re.compile(r"^[A-Za-z0-9._%+\-]{1,64}@[A-Za-z0-9.\-]{1,190}\.[A-Za-z]{2,24}$")
NICK_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9 ._\-]{1,14}[A-Za-z0-9._\-]$")  # 3 to 16, no space at either end

# results (the RESULT message's status byte)
OK = 0
BAD_EMAIL, NICK_TAKEN, NICK_BAD, REGISTER_SOON, EMAIL_SOON, BAD_CODE, BANNED, SIGN_IN_AGAIN, NOT_SIGNED_IN, \
    MAIL_FAILED, EMAIL_TAKEN, NO_ACCOUNT, LOCKED, NOT_ALLOWED, BAD_PASSWORD, NEED_UPDATE, PASSWORD_WEAK, \
    REGISTER_CLOSED = range(10, 28)

# how players sign in, the server owner's choice (--auth)
AUTH_NONE, AUTH_CODE, AUTH_OFFER, AUTH_PASSWORD = "none", "code", "offer", "password"
AUTH_MODES = (AUTH_NONE, AUTH_CODE, AUTH_OFFER, AUTH_PASSWORD)
PASSWORD_MIN, PASSWORD_MAX = 8, 64
OTP_MINUTES = 30              # an emailed one-time code works this long
OTP_EVERY = 90                # one one-time code email per account this often
OTP_TRIES = 5                 # wrong one-time codes before it stops working


def norm_code(text):
    return "".join(c for c in text.upper() if c in CODE_LETTERS)


def new_code():
    return "".join(secrets.choice(CODE_LETTERS) for _ in range(8))


def new_otp():
    return "%06d" % secrets.randbelow(1000000)


def hash_password(password, salt):
    """b"s1" + salt (16) + scrypt (32)"""
    return b"s1" + salt + hashlib.scrypt(password.encode("utf-8"), salt=salt, n=1 << 14, r=8, p=1, dklen=32)


def show_code(code):
    return code[:4] + "-" + code[4:]


def norm_email(text):
    return text.strip().lower()


def leet(text):
    """a name folded for the word filter: lower case letters only, look-alike digits and signs as letters"""
    text = unicodedata.normalize("NFKD", text.lower())
    table = str.maketrans("013457@$!|", "oieastasii")
    return "".join(c for c in text.translate(table) if "a" <= c <= "z")


def load_blocked(path):
    """the word filter's list: one word a line; "=word" blocks only a whole word of a name (short words that hide
    inside harmless ones), other words anywhere in it"""
    words = []
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                w = line.split("#")[0].strip()
                if w:
                    words.append(("=" + leet(w[1:])) if w.startswith("=") else leet(w))
    except FileNotFoundError:
        pass
    return words


def same_area(a, b, bits):
    """two addresses in the same /bits network (IPv4; IPv6 compares /48)"""
    try:
        x, y = ipaddress.ip_address(a), ipaddress.ip_address(b)
    except ValueError:
        return False
    if x.version != y.version:
        return False
    n = bits if x.version == 4 else 48
    return ipaddress.ip_network("%s/%d" % (x, n), strict=False) == ipaddress.ip_network("%s/%d" % (y, n), strict=False)


class Mailer:
    """sends the FN code emails: "log" writes them to the log only (tests); "smtp" through a mail service
    (FN2_MAIL_HOST, FN2_MAIL_PORT 587 STARTTLS or 465 TLS, FN2_MAIL_USER, FN2_MAIL_PASSWORD, FN2_MAIL_FROM)"""

    def __init__(self, env=os.environ):
        self.kind = env.get("FN2_MAIL", "log")
        self.host = env.get("FN2_MAIL_HOST", "")
        self.port = int(env.get("FN2_MAIL_PORT", "587"))
        self.user = env.get("FN2_MAIL_USER", "")
        self.password = env.get("FN2_MAIL_PASSWORD", "")
        self.sender = env.get("FN2_MAIL_FROM", self.user)
        self.outbox = env.get("FN2_MAIL_OUTBOX", "")  # "log" mode: also append the emails to this file (tests)

    def send(self, to, subject, body):
        if self.kind != "smtp":
            logging.info("mail (not sent, FN2_MAIL=log) to %s: %s", to, subject)
            if self.outbox:
                with open(self.outbox, "a", encoding="utf-8") as f:
                    f.write("To: %s\nSubject: %s\n\n%s\n.\n" % (to, subject, body))
            return True
        msg = EmailMessage()
        msg["From"], msg["To"], msg["Subject"] = self.sender, to, subject
        msg.set_content(body)
        try:
            context = ssl.create_default_context()
            if self.port == 465:
                with smtplib.SMTP_SSL(self.host, self.port, context=context, timeout=20) as s:
                    s.login(self.user, self.password)
                    s.send_message(msg)
            else:
                with smtplib.SMTP(self.host, self.port, timeout=20) as s:
                    s.starttls(context=context)
                    s.login(self.user, self.password)
                    s.send_message(msg)
            logging.info("mail sent to %s: %s", to, subject)
            return True
        except (OSError, smtplib.SMTPException) as e:
            logging.warning("mail to %s failed: %s", to, e)
            return False


class Accounts:
    def __init__(self, path, server_name="", support="", blocked_path=None, ip_bits=16, mailer=None, auth=AUTH_CODE):
        self.path = path
        self.auth = auth
        self.server_name = server_name
        self.support = support
        self.ip_bits = ip_bits
        self.mailer = mailer or Mailer()
        here = os.path.dirname(os.path.abspath(__file__))
        self.blocked = load_blocked(blocked_path or os.path.join(here, "blocked_names.txt"))
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        self.db = sqlite3.connect(path, isolation_level=None, check_same_thread=False)  # one worker thread uses it
        self.db.execute("PRAGMA journal_mode=WAL")
        self.db.executescript("""
            CREATE TABLE IF NOT EXISTS meta (k TEXT PRIMARY KEY, v BLOB);
            CREATE TABLE IF NOT EXISTS accounts (
                id INTEGER PRIMARY KEY, email TEXT UNIQUE NOT NULL, nick TEXT NOT NULL, nick_key TEXT UNIQUE NOT NULL,
                code_hash BLOB NOT NULL, role INTEGER NOT NULL DEFAULT 0, banned TEXT, created REAL NOT NULL,
                created_ip TEXT, last_seen REAL, bad_codes INTEGER NOT NULL DEFAULT 0, locked_until REAL DEFAULT 0,
                emailed REAL DEFAULT 0);
            CREATE TABLE IF NOT EXISTS devices (
                token_hash BLOB PRIMARY KEY, account INTEGER NOT NULL, device_hash BLOB NOT NULL, last_ip TEXT,
                last_seen REAL);
            CREATE TABLE IF NOT EXISTS registrations (ip TEXT PRIMARY KEY, at REAL NOT NULL);
            """)
        have = {r[1] for r in self.db.execute("PRAGMA table_info(accounts)")}
        for col, kind in (("pw_hash", "BLOB"), ("otp_hash", "BLOB"), ("otp_until", "REAL DEFAULT 0"),
                          ("otp_tries", "INTEGER DEFAULT 0"), ("otp_sent", "REAL DEFAULT 0")):
            if col not in have:  # an older accounts file: passwords and one-time codes added
                self.db.execute("ALTER TABLE accounts ADD COLUMN %s %s" % (col, kind))
        row = self.db.execute("SELECT v FROM meta WHERE k='pepper'").fetchone()
        if row:
            self.pepper = row[0]
        else:
            self.pepper = secrets.token_bytes(32)
            self.db.execute("INSERT INTO meta VALUES ('pepper', ?)", (self.pepper,))
        try:
            os.chmod(path, 0o600)
        except OSError:
            pass

    def hash(self, what, data):
        return hmac.new(self.pepper, what + b":" + data, hashlib.sha256).digest()

    # ---- checks
    def nick_ok(self, nick):
        if not NICK_RE.match(nick) or "  " in nick:
            return False
        folded = leet(nick)
        tokens = {leet(t) for t in re.split(r"[ ._\-]+", nick)} | {folded}
        for w in self.blocked:
            if w.startswith("=") and w[1:] in tokens or not w.startswith("=") and w and w in folded:
                return False
        return True

    @staticmethod
    def nick_key(nick):
        return leet(nick) + "|" + re.sub(r"[^a-z0-9]", "", nick.lower())

    def by_email(self, email):
        return self.db.execute("SELECT id, nick, role, banned, bad_codes, locked_until, emailed, code_hash FROM accounts "
                               "WHERE email=?", (norm_email(email),)).fetchone()

    # ---- what the game asks
    def passwords(self):
        return self.auth in (AUTH_OFFER, AUTH_PASSWORD)

    def emails(self):
        return self.mailer.kind == "smtp" or bool(self.mailer.outbox)

    def check_email(self, email):
        """(OK, nickname, has a password) for a known address, (NO_ACCOUNT, "", False) for a new one"""
        if not EMAIL_RE.match(email.strip()):
            return BAD_EMAIL, "", False
        row = self.by_email(email)
        if not row:
            return NO_ACCOUNT, "", False
        return (BANNED, "", False) if row[3] else (OK, row[1], self.has_password(row[0]))

    def has_password(self, aid):
        row = self.db.execute("SELECT pw_hash FROM accounts WHERE id=?", (aid,)).fetchone()
        return bool(row and row[0])

    def register(self, email, nick, ip, now=None):
        """a new account; its FN code goes to the email address. (status, seconds to wait)"""
        now = now or time.time()
        email, nick = norm_email(email), nick.strip()
        if not EMAIL_RE.match(email):
            return BAD_EMAIL, 0
        if self.by_email(email):
            return EMAIL_TAKEN, 0
        if not self.nick_ok(nick):
            return NICK_BAD, 0
        if self.db.execute("SELECT 1 FROM accounts WHERE nick_key=?", (self.nick_key(nick),)).fetchone():
            return NICK_TAKEN, 0
        row = self.db.execute("SELECT at FROM registrations WHERE ip=?", (ip,)).fetchone()
        if row and now - row[0] < REGISTER_EVERY:
            return REGISTER_SOON, int(REGISTER_EVERY - (now - row[0]))
        code = new_code()
        if self.passwords():  # no FN code to keep: a one-time code by email (when the server sends any), then a password
            otp = new_otp()
            if self.emails() and not self.mail_otp(email, nick, otp, new=True):
                return MAIL_FAILED, 0
            self.db.execute("INSERT INTO accounts (email, nick, nick_key, code_hash, created, created_ip, otp_hash, "
                            "otp_until, otp_sent) VALUES (?,?,?,?,?,?,?,?,?)",
                            (email, nick, self.nick_key(nick), self.hash(b"code", secrets.token_bytes(16)), now, ip,
                             self.hash(b"otp", otp.encode()), now + OTP_MINUTES * 60, now))
        else:
            if not self.mail_code(email, nick, code, new=True):
                return MAIL_FAILED, 0
            self.db.execute("INSERT INTO accounts (email, nick, nick_key, code_hash, created, created_ip, emailed) "
                            "VALUES (?,?,?,?,?,?,?)", (email, nick, self.nick_key(nick), self.hash(b"code", code.encode()),
                                                       now, ip, now))
        self.db.execute("INSERT OR REPLACE INTO registrations VALUES (?, ?)", (ip, now))
        logging.info("account registered: %s (%s) from %s", nick, email, ip)
        return OK, 0

    def new_code(self, email, now=None):
        """a lost FN code: a new one by email (the old one stops working). (status, seconds to wait)"""
        now = now or time.time()
        row = self.by_email(email)
        if not row:
            return NO_ACCOUNT, 0
        if row[3]:
            return BANNED, 0
        if now - (row[6] or 0) < EMAIL_EVERY:
            return EMAIL_SOON, int(EMAIL_EVERY - (now - row[6]))
        code = new_code()
        if not self.mail_code(norm_email(email), row[1], code, new=False):
            return MAIL_FAILED, 0
        self.db.execute("UPDATE accounts SET code_hash=?, pw_hash=NULL, emailed=?, bad_codes=0, locked_until=0 WHERE id=?",
                        (self.hash(b"code", code.encode()), now, row[0]))
        self.db.execute("DELETE FROM devices WHERE account=?", (row[0],))  # every device signs in again
        logging.info("new FN code emailed: %s", row[1])
        return OK, 0

    def sign_in(self, email, code, device, ip, now=None):
        """(status, login pass, nickname, role)"""
        now = now or time.time()
        row = self.by_email(email)
        if not row:
            return NO_ACCOUNT, b"", "", 0
        aid, nick, role, banned, bad, locked, _, code_hash = row
        if banned:
            return BANNED, b"", "", 0
        if locked and locked > now:
            return LOCKED, b"", "", 0
        if not hmac.compare_digest(code_hash, self.hash(b"code", norm_code(code).encode())):
            bad += 1
            locked = now + LOCK_SECONDS if bad >= BAD_CODES_BEFORE_LOCK else 0
            self.db.execute("UPDATE accounts SET bad_codes=?, locked_until=? WHERE id=?",
                            (0 if locked else bad, locked, aid))
            return (LOCKED if locked else BAD_CODE), b"", "", 0
        token = secrets.token_bytes(16)
        self.db.execute("UPDATE accounts SET bad_codes=0, locked_until=0, last_seen=? WHERE id=?", (now, aid))
        self.db.execute("DELETE FROM devices WHERE account=? AND device_hash=?", (aid, self.hash(b"device", device)))
        self.db.execute("INSERT INTO devices VALUES (?,?,?,?,?)",
                        (self.hash(b"token", token), aid, self.hash(b"device", device), ip, now))
        logging.info("signed in: %s from %s", nick, ip)
        return OK, token, nick, role

    def resume(self, token, device, ip, now=None):
        """a saved login pass: (status, nickname, role, account id); SIGN_IN_AGAIN for another device or area"""
        now = now or time.time()
        th = self.hash(b"token", token)
        row = self.db.execute("SELECT d.account, d.device_hash, d.last_ip, a.nick, a.role, a.banned FROM devices d "
                              "JOIN accounts a ON a.id=d.account WHERE d.token_hash=?", (th,)).fetchone()
        if not row:
            return SIGN_IN_AGAIN, "", 0, 0
        aid, device_hash, last_ip, nick, role, banned = row
        if banned:
            return BANNED, "", 0, 0
        if not hmac.compare_digest(device_hash, self.hash(b"device", device)) or not same_area(ip, last_ip, self.ip_bits):
            self.db.execute("DELETE FROM devices WHERE token_hash=?", (th,))
            logging.info("%s: login pass from another device or area (%s, last %s): signing in again", nick, ip, last_ip)
            return SIGN_IN_AGAIN, "", 0, 0
        self.db.execute("UPDATE devices SET last_ip=?, last_seen=? WHERE token_hash=?", (ip, now, th))
        self.db.execute("UPDATE accounts SET last_seen=? WHERE id=?", (now, aid))
        return OK, nick, role, aid

    def sign_in_password(self, email, password, device, ip, now=None):
        """(status, login pass, nickname, role)"""
        now = now or time.time()
        row = self.by_email(email)
        if not row:
            return NO_ACCOUNT, b"", "", 0
        aid, nick, role, banned, bad, locked = row[:6]
        if banned:
            return BANNED, b"", "", 0
        if locked and locked > now:
            return LOCKED, b"", "", 0
        stored = self.db.execute("SELECT pw_hash FROM accounts WHERE id=?", (aid,)).fetchone()[0]
        if not stored or not hmac.compare_digest(stored, hash_password(password, stored[2:18])):
            bad += 1
            locked = now + LOCK_SECONDS if bad >= BAD_CODES_BEFORE_LOCK else 0
            self.db.execute("UPDATE accounts SET bad_codes=?, locked_until=? WHERE id=?", (0 if locked else bad, locked, aid))
            return (LOCKED if locked else BAD_PASSWORD), b"", "", 0
        logging.info("signed in with a password: %s from %s", nick, ip)
        return OK, self.new_device(aid, device, ip, now), nick, role

    def new_device(self, aid, device, ip, now):
        """a login pass for this device (the old one for it stops working)"""
        token = secrets.token_bytes(16)
        self.db.execute("UPDATE accounts SET bad_codes=0, locked_until=0, last_seen=? WHERE id=?", (now, aid))
        self.db.execute("DELETE FROM devices WHERE account=? AND device_hash=?", (aid, self.hash(b"device", device)))
        self.db.execute("INSERT INTO devices VALUES (?,?,?,?,?)",
                        (self.hash(b"token", token), aid, self.hash(b"device", device), ip, now))
        return token

    def mail_one_time(self, email, now=None):
        """a one-time code by email, to confirm the address before a password is set (a new one, a forgotten one,
        or an account moving over from FN codes). (status, seconds to wait)"""
        now = now or time.time()
        row = self.by_email(email)
        if not row:
            return NO_ACCOUNT, 0
        if row[3]:
            return BANNED, 0
        if not self.emails():
            return MAIL_FAILED, 0
        sent = self.db.execute("SELECT otp_sent FROM accounts WHERE id=?", (row[0],)).fetchone()[0] or 0
        if now - sent < OTP_EVERY:
            return EMAIL_SOON, int(OTP_EVERY - (now - sent))
        otp = new_otp()
        if not self.mail_otp(norm_email(email), row[1], otp, new=False):
            return MAIL_FAILED, 0
        self.db.execute("UPDATE accounts SET otp_hash=?, otp_until=?, otp_tries=0, otp_sent=? WHERE id=?",
                        (self.hash(b"otp", otp.encode()), now + OTP_MINUTES * 60, now, row[0]))
        logging.info("one-time code emailed: %s", row[1])
        return OK, 0

    def set_password(self, email, otp, password, device, ip, signed_in=None, now=None):
        """a password set with an emailed one-time code; or, on a server that sends no email, with none by the
        account's own game key (signed_in: the account id it signed in or registered as) while it has no password
        yet. Signs in: (status, login pass, nickname, role)"""
        now = now or time.time()
        row = self.by_email(email)
        if not row:
            return NO_ACCOUNT, b"", "", 0
        aid, nick, role, banned = row[:4]
        if banned:
            return BANNED, b"", "", 0
        code = "".join(c for c in otp if c.isdigit())
        if not password and code:  # the code checked alone, before the game asks for the password (nothing changes)
            otp_hash, until, tries = self.db.execute("SELECT otp_hash, otp_until, otp_tries FROM accounts WHERE id=?",
                                                     (aid,)).fetchone()
            if not otp_hash or (until or 0) < now or (tries or 0) >= OTP_TRIES:
                return BAD_CODE, b"", "", 0
            if not hmac.compare_digest(otp_hash, self.hash(b"otp", code.encode())):
                self.db.execute("UPDATE accounts SET otp_tries=otp_tries+1 WHERE id=?", (aid,))
                return BAD_CODE, b"", "", 0
            return OK, b"", nick, role
        if not PASSWORD_MIN <= len(password) <= PASSWORD_MAX:
            return PASSWORD_WEAK, b"", "", 0
        otp_hash, until, tries, pw = self.db.execute("SELECT otp_hash, otp_until, otp_tries, pw_hash FROM accounts "
                                                     "WHERE id=?", (aid,)).fetchone()
        if code:
            if not otp_hash or (until or 0) < now or (tries or 0) >= OTP_TRIES:
                return BAD_CODE, b"", "", 0
            if not hmac.compare_digest(otp_hash, self.hash(b"otp", code.encode())):
                self.db.execute("UPDATE accounts SET otp_tries=otp_tries+1 WHERE id=?", (aid,))
                return BAD_CODE, b"", "", 0
        elif self.emails() or signed_in != aid or pw:
            return BAD_CODE, b"", "", 0
        salt = secrets.token_bytes(16)
        self.db.execute("UPDATE accounts SET pw_hash=?, otp_hash=NULL, otp_until=0, otp_tries=0, code_hash=? WHERE id=?",
                        (hash_password(password, salt), self.hash(b"code", secrets.token_bytes(16)), aid))
        self.db.execute("DELETE FROM devices WHERE account=?", (aid,))  # every other device signs in with the password
        logging.info("password set: %s", nick)
        return OK, self.new_device(aid, device, ip, now), nick, role

    def mail_otp(self, email, nick, otp, new):
        name = self.server_name or "Fight Night Round 2"
        lines = [
            "Hi %s," % nick, "",
            ("Welcome to %s." % name) if new else ("Here is your code for %s." % name), "",
            "Your code: %s %s" % (otp[:3], otp[3:]), "",
            "Type it in the game, then choose your password. It works for %d minutes." % OTP_MINUTES,
            "If you did not ask for this, you can ignore this email.",
        ]
        if self.support:
            lines += ["", "Lost access to this email address? Write to %s." % self.support]
        return self.mailer.send(email, "Your code for %s: %s" % (name, otp), "\n".join(lines))

    def account_id(self, email):
        row = self.by_email(email)
        return row[0] if row else None

    def mail_code(self, email, nick, code, new):
        name = self.server_name or "Fight Night Round 2"
        lines = [
            "Hi %s," % nick, "",
            ("Welcome to %s." % name) if new else ("Here is your new FN code for %s." % name), "",
            "Your FN code: %s" % show_code(code), "",
            "Keep this email. You need this code to sign in on a new device, or when you play from somewhere new.",
            None if new else "Your old code no longer works.",
            "If you did not ask for this, you can ignore this email.",
        ]
        if self.support:
            lines += ["", "Lost access to this email address? Write to %s." % self.support]
        subject = ("Your FN code for %s" if new else "Your new FN code for %s") % name
        return self.mailer.send(email, subject, "\n".join(l for l in lines if l is not None))

    # ---- the owner's command line
    def make(self, email, nick, role=PLAYER):
        """an account made by hand (no email sent): its FN code"""
        email = norm_email(email)
        if not EMAIL_RE.match(email):
            raise ValueError("not an email address: %s" % email)
        if self.by_email(email):
            raise ValueError("already registered: %s" % email)
        if not NICK_RE.match(nick):
            raise ValueError("nicknames: 3 to 16 letters, digits, spaces, . _ -")
        if self.db.execute("SELECT 1 FROM accounts WHERE nick_key=?", (self.nick_key(nick),)).fetchone():
            raise ValueError("nickname taken: %s" % nick)
        code = new_code()
        self.db.execute("INSERT INTO accounts (email, nick, nick_key, code_hash, role, created, created_ip) "
                        "VALUES (?,?,?,?,?,?,?)", (email, nick, self.nick_key(nick), self.hash(b"code", code.encode()),
                                                   role, time.time(), "by hand"))
        return code

    def reset_code(self, email):
        """a new FN code made by hand (shown, not emailed)"""
        row = self.by_email(email)
        if not row:
            raise ValueError("no such account: %s" % email)
        code = new_code()
        self.db.execute("UPDATE accounts SET code_hash=?, pw_hash=NULL, bad_codes=0, locked_until=0 WHERE id=?",
                        (self.hash(b"code", code.encode()), row[0]))
        self.db.execute("DELETE FROM devices WHERE account=?", (row[0],))
        return code

    def set(self, email, **fields):
        row = self.by_email(email)
        if not row:
            raise ValueError("no such account: %s" % email)
        for k, v in fields.items():
            self.db.execute("UPDATE accounts SET %s=? WHERE id=?" % k, (v, row[0]))
        if fields.get("banned"):
            self.db.execute("DELETE FROM devices WHERE account=?", (row[0],))

    def remove(self, email):
        row = self.by_email(email)
        if not row:
            raise ValueError("no such account: %s" % email)
        self.db.execute("DELETE FROM devices WHERE account=?", (row[0],))
        self.db.execute("DELETE FROM accounts WHERE id=?", (row[0],))

    # ---- the owner and admins, from the game
    def meta(self, k, default=""):
        row = self.db.execute("SELECT v FROM meta WHERE k=?", (k,)).fetchone()
        return row[0] if row else default

    def set_meta(self, k, v):
        self.db.execute("INSERT OR REPLACE INTO meta VALUES (?, ?)", (k, v))

    def page(self, first, count):
        """(total, [(id, nick, role, banned, last_seen)]) in nickname order"""
        total = self.db.execute("SELECT COUNT(*) FROM accounts").fetchone()[0]
        rows = self.db.execute("SELECT id, nick, role, banned, last_seen FROM accounts ORDER BY nick_key LIMIT ? OFFSET ?",
                               (count, first)).fetchall()
        return total, rows

    def act(self, actor_id, actor_role, target_id, action, reason=""):
        """an admin's action on an account: 1 ban, 2 unban, 3 email a new FN code, 4 make admin, 5 make player,
        6 a new FN code shown to the admin (to pass on). (status, seconds to wait, the code shown)"""
        row = self.db.execute("SELECT email, nick, role FROM accounts WHERE id=?", (target_id,)).fetchone()
        if not row:
            return NO_ACCOUNT, 0, ""
        email, nick, role = row
        if actor_role < ADMIN or target_id == actor_id or role >= actor_role and actor_role != OWNER or role == OWNER:
            return NOT_ALLOWED, 0, ""
        if action in (4, 5) and actor_role != OWNER:
            return NOT_ALLOWED, 0, ""
        if action == 1:
            self.set(email, banned=reason or "banned in the game")
        elif action == 2:
            self.set(email, banned=None)
        elif action == 3:
            return self.new_code(email) + ("",)
        elif action == 6:
            code = self.reset_code(email)
            logging.info("new FN code shown to account %d for %s", actor_id, nick)
            return OK, 0, show_code(code)
        elif action == 4:
            self.set(email, role=ADMIN)
        elif action == 5:
            self.set(email, role=PLAYER)
        else:
            return NOT_ALLOWED, 0, ""
        logging.info("admin action %d on %s by account %d", action, nick, actor_id)
        return OK, 0, ""

    def listing(self):
        return self.db.execute("SELECT email, nick, role, banned, created, last_seen FROM accounts ORDER BY created")
