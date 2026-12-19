"""Server pages (protocol 3): menus the server makes for the game, so what a server offers grows with no new game.

The game asks PAGE (0x24): page id, input (what was typed, or "yes"), its netplay build u32, its launcher package
(the SHA-256 the launcher installed, or empty), the row kinds it knows (u32 bits). The answer PAGE_R (0x25): status
(0 ok, else a message in the title's place), title, say, rows u8, each label, say, kind u8, arg; every string has a
u16 length. A page fits one packet (PAGE_BYTES).

Row kinds: 0 open page arg; 1 type a line (say is the prompt), sent to page arg as input; 2 copy arg; 3 back;
4 a yes/no question (say), yes asks page arg with input "yes"; 5 update (the game closes and opens its launcher);
6 show arg as a message. A game that doesn't know a kind shows the row's say.

Pages come from two places:
- built in: "@start" (asked right after sign-in: an update offer when the game's package is older than the update
  feed's, else pages.json's "@start", else nothing), "" (the MORE menu), "online" (who is signed in now) and "update".
- <state>/pages.json, edited by the server's owner and read again when it changes:
    {"": {"rows": [{"label": "NEWS", "kind": "page", "arg": "news"}]},
     "news": {"title": "NEWS", "say": "Fight night on Friday at 8 PM.", "rows": []},
     "@start": {"say": "Welcome! Fight night is Friday."}}
  kind is page, type, copy, back, ask, update or text (or the number); "role": 1 keeps a page to admins, 2 to the owner.
  A pages.json row list for "" comes before the built-in rows.
New server features (messages, leaderboards, events) are more built-in pages here: the game needs nothing new.
"""
import json
import logging
import os
import struct
import time

OK, NOT_FOUND = 0, 1
KINDS = {"page": 0, "type": 1, "copy": 2, "back": 3, "ask": 4, "update": 5, "text": 6}
PAGE_BYTES = 1300
MAX_ROWS = 6


def put16(s, limit=600):
    b = s.encode("utf-8")[:limit]
    return struct.pack("<H", len(b)) + b


def row(label, say="", kind="page", arg=""):
    return {"label": label, "say": say, "kind": kind, "arg": arg}


class Pages:
    def __init__(self, state, server):
        self.state, self.server = state, server
        self.file = os.path.join(state, "pages.json")
        self.feed = os.path.join(state, "www", "updates", "latest.json")
        self._static, self._static_at = {}, None
        self._feed, self._feed_at = {}, None

    def static(self):
        try:
            at = os.path.getmtime(self.file)
        except OSError:
            return {}
        if at != self._static_at:
            try:
                with open(self.file, encoding="utf-8") as f:
                    data = json.load(f)
                self._static = data if isinstance(data, dict) else {}
            except (OSError, ValueError) as e:
                logging.warning("pages: %s: %s", self.file, e)
                self._static = {}
            self._static_at = at
        return self._static

    def newest_package(self):
        """the update feed's package hash (www/updates/latest.json), empty when there is none"""
        try:
            at = os.path.getmtime(self.feed)
        except OSError:
            return ""
        if at != self._feed_at:
            try:
                with open(self.feed, encoding="utf-8") as f:
                    self._feed = json.load(f)
            except (OSError, ValueError):
                self._feed = {}
            self._feed_at = at
        p = self._feed.get("package") if isinstance(self._feed, dict) else None
        return p.get("sha256", "") if isinstance(p, dict) else ""

    def has_more(self):
        """the MORE menu has rows of the owner's own (pages.json's "")"""
        page = self.static().get("")
        return isinstance(page, dict) and bool(page.get("rows"))

    def outdated(self, stamp):
        newest = self.newest_package()
        return bool(stamp and newest and stamp.strip().lower() != newest.lower())

    def answer(self, pid, text, gkey, stamp):
        """(status, title, say, rows)"""
        static = self.static()
        page = static.get(pid) if isinstance(static.get(pid), dict) else None
        if page and int(page.get("role", 0)) > gkey.role:
            page = None
        if pid == "@start":
            if self.outdated(stamp):
                return self.update_page(start=True)
            if page:
                return OK, page.get("title", ""), page.get("say", ""), list(page.get("rows", []))
            return OK, "", "", []
        if pid == "update":
            return self.update_page()
        if pid == "online":
            now = time.monotonic()
            nicks = sorted({g.nick for g in self.server.gkeys.values() if g.nick and now - g.seen < 300}, key=str.lower)
            say = ("%d signed in now: %s." % (len(nicks), ", ".join(nicks[:40]))) if nicks else "Nobody else is signed in."
            return OK, "ONLINE NOW", say, [row("LOOK AGAIN", "", "page", "online")]
        if pid == "":
            rows = list(page.get("rows", [])) if page else []
            if self.outdated(stamp):
                rows.insert(0, row("UPDATE THE GAME", "A NEW VERSION OF THE GAME IS OUT", "page", "update"))
            rows.append(row("ONLINE NOW", "WHO IS SIGNED IN NOW"))
            rows[-1]["arg"] = "online"
            return OK, page.get("title", "MORE") if page else "MORE", page.get("say", "") if page else "", rows
        if page:
            return OK, page.get("title", ""), page.get("say", ""), list(page.get("rows", []))
        return NOT_FOUND, "THAT ISN'T ON THIS SERVER ANY MORE.", "", []

    def update_page(self, start=False):  # noqa: ARG002 (the same either way)
        notes = self._feed.get("notes", "") if isinstance(self._feed, dict) else ""
        say = "A new version of the game is out." + (" " + notes if notes else "") + \
              " Update now? The game closes and its launcher gets the new version; your saves are kept."
        return OK, "UPDATE", say, [row("UPDATE NOW", "CLOSE THE GAME AND UPDATE IT", "update"),
                                   row("LATER", "CARRY ON WITH THIS VERSION", "back")]

    def encode(self, rid, kind, status, title, say, rows, known=0x7F):
        out = struct.pack("<BIB", kind, rid, status) + put16(title, 100) + put16(say, 600)
        body = b""
        count = 0
        for r in rows[:MAX_ROWS]:
            k = r.get("kind", "page")
            k = KINDS.get(k, 6) if isinstance(k, str) else int(k)
            if not (known >> k) & 1:  # the game doesn't know it: a message with its say
                k, arg = 6, r.get("say", "") or r.get("label", "")
            else:
                arg = r.get("arg", "")
            entry = put16(r.get("label", "")[:24], 60) + put16(r.get("say", ""), 200) + bytes([k]) + put16(arg, 300)
            if len(out) + 1 + len(body) + len(entry) > PAGE_BYTES:
                break
            body += entry
            count += 1
        return out + bytes([count]) + body
