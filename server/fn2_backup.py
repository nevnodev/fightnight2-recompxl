#!/usr/bin/env python3
"""A backup of the server's state: the accounts (copied safely while the server runs), invite codes, server pages,
the server's key and its settings, as one .tar.gz in /var/backups/fn2-server (root only), the newest KEEP kept.
Run by the fn2-backup timer each day (install.sh); `fn2-backup` makes one by hand. Restore: stop fn2-server, unpack
the archive's state/ into /var/lib/fn2-server (owner fn2) and etc/ into /etc, start it again.
Update files (www) are left out: they come from the game maker's PC and are signed there."""
import io
import os
import sqlite3
import sys
import tarfile
import tempfile
import time

STATE = os.environ.get("FN2_STATE", "/var/lib/fn2-server")
OUT = os.environ.get("FN2_BACKUPS", "/var/backups/fn2-server")
KEEP = int(os.environ.get("FN2_BACKUPS_KEEP", "14"))


def main():
    os.makedirs(OUT, mode=0o700, exist_ok=True)
    name = time.strftime("fn2-server-%Y%m%d-%H%M%S.tar.gz")
    path = os.path.join(OUT, name)
    tmp = path + ".part"
    with tarfile.open(tmp, "w:gz") as tar:
        db = os.path.join(STATE, "accounts.db")
        if os.path.exists(db):
            with tempfile.TemporaryDirectory() as d:  # sqlite's own backup: consistent while the server writes
                copy = os.path.join(d, "accounts.db")
                src, dst = sqlite3.connect("file:%s?mode=ro" % db, uri=True), sqlite3.connect(copy)
                src.backup(dst)
                dst.close()
                src.close()
                tar.add(copy, "state/accounts.db")
        for f in ("invites.json", "pages.json", "server_key", "blocked_names.txt"):
            p = os.path.join(STATE, f)
            if os.path.exists(p):
                tar.add(p, "state/" + f)
        for p in ("/etc/fn2-server.env", "/etc/fn2-server-mail.env"):
            if os.path.exists(p):
                tar.add(p, "etc/" + os.path.basename(p))
        info = tarfile.TarInfo("README.txt")
        text = ("fn2-server backup %s. Restore: systemctl stop fn2-server; copy state/* to %s (chown fn2); "
                "etc/* to /etc; systemctl start fn2-server.\n" % (time.strftime("%Y-%m-%d %H:%M"), STATE)).encode()
        info.size = len(text)
        tar.addfile(info, io.BytesIO(text))
    os.chmod(tmp, 0o600)
    os.replace(tmp, path)
    old = sorted(f for f in os.listdir(OUT) if f.startswith("fn2-server-") and f.endswith(".tar.gz"))
    for f in old[:-KEEP] if KEEP > 0 else []:
        os.remove(os.path.join(OUT, f))
    print("backup: %s (%d bytes), %d kept" % (path, os.path.getsize(path), min(len(old), KEEP)))


if __name__ == "__main__":
    sys.exit(main())
