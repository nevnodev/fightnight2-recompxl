# Fight Night Round 2 online server

A small server for online fights: it gives a host a four-letter code, tells a joiner where the host is, and helps
the two games connect to each other directly (UDP hole punching). When a direct connection can't be made (strict
routers, some mobile networks), it forwards the fight's packets between them (the relay).

The game is not tied to any server. Players type a server's address in the game (ONLINE in the title menu's
ONLINE / LAN / QUIT row); the game asks the server its name and keeps it in `servers.txt` beside the game, so a
player can keep several servers and pick one each time.

Players have accounts: an email address, a nickname, and an FN code the server emails them (no passwords). Everything
between the game and the server is encrypted.

It is two Python files and one common library (`cryptography`), so anyone can run one.

## What it needs

- Any Linux box with Python 3.8 or newer, its `cryptography` package and systemd (the smallest VPS plan is plenty:
  1 vCPU, 512 MB to 1 GB). The installer adds the package on Ubuntu and Debian.
- An email account or service to send FN codes from (see Email).
- One UDP port open to the internet, 41960 unless you pick another.
- About 10 KB/s each way for a relayed fight (most fights connect directly and cost the server nothing).

## Install (Ubuntu or Debian)

Copy this folder to the server, then as root:

```sh
sudo sh install.sh "My Server Name"          # or: sudo sh install.sh "My Server Name" 41960
```

That makes a `fn2` system user, copies the server to `/opt/fn2-server`, writes `/etc/fn2-server.env` (name and port),
and starts the `fn2-server` systemd service, which restarts on its own and at boot. Running it again updates it and
keeps your settings. The server's key, accounts and invite codes live in `/var/lib/fn2-server`; back that folder up.

Check on it with `systemctl status fn2-server` and `journalctl -u fn2-server -f`.

## Accounts

A player picks the server in the game and types their email address.

- A new address: the game asks for a nickname, and the server emails an FN code (eight letters and digits, such as
  EKWG-J2JS). The player types it in, and they're signed in.
- A known address: "welcome back", then the FN code.
- After that the game remembers them. It asks for the FN code again on another device, or when they play from an
  address far from the last one (another /16 network; set `FN2_SERVER_IP_BITS` to change that).
- A lost code: the player leaves the FN code empty, and the server emails a new one (the old one stops working).

Limits: one new account per internet address every 5 hours, one code email per address every 20 minutes, and an
account is locked for 15 minutes after 8 wrong FN codes. Nicknames are 3 to 16 letters, digits, spaces, dots, dashes
and underscores, unique, and checked against `blocked_names.txt` (the worst slurs; add your own lines).

The server keeps only scrambled (keyed hash) copies of FN codes and login passes, so even you can't read them: a lost
code is replaced, never resent.

Manage accounts as root with `fn2-account`:

```sh
fn2-account list                                   # everyone: nickname, role, email, joined, last seen
fn2-account new you@example.com "NevEd" --role owner   # an account made by hand: prints its FN code
fn2-account role sam@example.com admin             # owner, admin or player
fn2-account ban sam@example.com --reason "cheating"
fn2-account unban sam@example.com
fn2-account code sam@example.com                   # a new FN code, printed for you to pass on
fn2-account remove sam@example.com
```

Set your own account's role to `owner` (that only works from here, never from the game).

## How players sign in

You choose, with `FN2_SERVER_AUTH` in `/etc/fn2-server.env` (or `--auth`), then `systemctl restart fn2-server`:

- `code` (the default): email and FN code, as above.
- `offer`: FN codes still work, and the game offers each player a password once. New players choose a password.
- `password`: email and password. A new player confirms their email with a six-digit code the server emails, then
  chooses a password. A player who still has an FN code signs in as usual one last time; the game then says the
  server is moving to email sign-in, emails them a code, and they choose a password. Their FN code stops working.
  "Forgot it?" emails a code to choose a new one. Older game builds are told to update.
- `none`: no accounts at all. Players type a nickname and play (unique among those online). Good for a private
  server among friends, with invite codes or a firewall keeping strangers out.

On a server that sends no email, players choose their password straight after registering (or when moving over),
with no code. `FN2_SERVER_REGISTER=closed` stops new accounts from the game: only the ones you make with
`fn2-account new` can sign in. `fn2-account code` (or an admin's "new FN code") clears that player's password, so
they sign in with the code and choose a new one: that is how you reset a forgotten password by hand.

Passwords are 8 to 64 characters, kept as scrypt hashes. One-time codes work for 30 minutes, one email per account
every 90 seconds; wrong passwords count towards the same 15-minute lock as FN codes.

## Email

The server sends FN codes through an email account or service over SMTP. Most VPS providers block direct mail
(port 25) on new servers, so it can't send mail by itself. Put the settings in `/etc/fn2-server-mail.env` (only root
can read it), then `systemctl restart fn2-server`. Until then, codes are only written to the log
(`journalctl -u fn2-server`), which is fine for testing.

**A Gmail account** (quickest; about 500 emails a day). Use a new Gmail account just for the server. Turn on 2-Step
Verification for it, then make an app password at https://myaccount.google.com/apppasswords. Then:

```sh
FN2_MAIL=smtp
FN2_MAIL_HOST=smtp.gmail.com
FN2_MAIL_PORT=587
FN2_MAIL_USER=yourserver@gmail.com
FN2_MAIL_PASSWORD=the 16-letter app password
FN2_MAIL_FROM=My Server <yourserver@gmail.com>
FN2_SERVER_SUPPORT=yourserver@gmail.com
```

**Your own domain and an email service** (better for a public server: fewer emails in spam). Services such as Brevo
or Resend have free plans. Add your domain in the service and the DNS records it gives you, make an SMTP key, and use
its SMTP host, port, user and key in the same lines, with `FN2_MAIL_FROM` an address on your domain.

`FN2_SERVER_SUPPORT` is shown in every FN code email as the address to write to when a player has lost access to
their email.

## Invite codes (the first online build)

Games from the first online build (protocol 2) use invite codes instead of accounts; the server still takes them.
By default the server only talks to players with a valid invite code, so strangers can't use its lobbies or its relay.
Give each player their own code; a player types it once when adding the server in the game, and the game keeps it
with the server in `servers.txt`.

```sh
fn2-invite new --note "Sam"     # prints a new code, such as EKWG-J2JS
fn2-invite list                 # every code, who it is for, and whether it still works
fn2-invite revoke EKWG-J2JS     # that player can no longer use the server
```

The running server picks up changes within 5 seconds; no restart needed. The codes are kept in
`/var/lib/fn2-server/invites.json`. Messages with a wrong code get only a tiny refusal (never bigger than what was
sent, so the server can't be used to flood someone else), and an address that sends 10 wrong codes is ignored for 10
minutes.

To let those older games in without codes, add `FN2_SERVER_OPEN=1` to `/etc/fn2-server.env` and restart it
(`systemctl restart fn2-server`).

Accounts and invite codes keep strangers out of the server's game features; they don't stop a flood of traffic aimed
at the server's address (a DDoS). For that, use your provider's DDoS protection or firewall.

## Server pages (MORE)

The game's server menu has a MORE row, and right after signing in the game asks the server for a start page. Both are
menus the server makes (fn2_pages.py), so a server can offer more with no new game. Built in: an update offer when the
player's game is older than the update feed below, and ONLINE NOW (who is signed in). Your own pages go in
`/var/lib/fn2-server/pages.json` (read again whenever it changes); fn2_pages.py's notes show the format, such as:

    {"": {"rows": [{"label": "NEWS", "kind": "page", "arg": "news"}]},
     "news": {"title": "NEWS", "say": "Fight night is Friday at 8 PM.", "rows": []},
     "@start": {"say": "Welcome! Fight night is Friday."}}

## Updates for the launcher

The server also hands out files over HTTP on the same port number (TCP), from `/var/lib/fn2-server/www`. The game's
launcher can take its updates from there: a file named `FightNight2-updates.txt` beside the launcher says where, and
with which public key:

    url http://YOUR.SERVER:41960/updates/
    key <the public key>

Updates are signed on your own PC with `sdk/launcher/tools/feed_sign.py` (`keygen` once, keeping the key file private;
then `sign KEY FOLDER` over a folder holding the new `FightNight2-package.zip` and/or `FightNight2Launcher.exe`); copy
that folder's files, `latest.json` and `latest.json.sig` into `/var/lib/fn2-server/www/updates`. The launcher only takes
what that signature covers, so the server can't hand out anything else. A launcher checks at each start; the game
offers players with an older version an UPDATE button (it closes and opens the launcher).

## Backups

install.sh sets up a daily backup (the fn2-backup timer, 04:30 server time): the accounts, invite codes, pages, the
server's key and its settings, as one archive in `/var/backups/fn2-server` (root only), the last 14 kept. `fn2-backup`
makes one now. To restore: `systemctl stop fn2-server`, unpack the archive, copy `state/*` into `/var/lib/fn2-server`
(`chown fn2`) and `etc/*` into `/etc`, then `systemctl start fn2-server`. Keep a copy off the server too: these live on
the same disk as the server.

To copy them off the server (Google Drive, Dropbox, S3, anything rclone supports): install rclone, make a remote with
`rclone config` (an rclone `crypt` remote over it is best, since the archives hold the server's key and its mail
password; keep the crypt password somewhere other than the server, or the copies cannot be opened without it), then
put `FN2_BACKUPS_REMOTE=yourremote:fn2-server-backups` in `/etc/fn2-backup.env`. After each backup the folder is
mirrored there, so the remote holds the same newest 14. To restore from it: `rclone copy yourremote:fn2-server-backups
/tmp/b` on any machine with that rclone config.

## Firewall

Open the UDP port, and keep SSH open before you turn a firewall on:

```sh
ufw allow OpenSSH
ufw allow 41960/udp
ufw enable
```

If your provider has its own firewall in its dashboard (Vultr, AWS, Hetzner...), allow UDP 41960 there too.

## Run it by hand (any OS)

```sh
python3 fn2_server.py --name "My Server Name" --port 41960
```

## Limits

Built in, in `fn2_server.py`: 4 waiting lobbies per IP address, 500 fights at once, 40 server messages a second per
address, 64 KB/s per relayed player. A waiting lobby goes after 15 s without word from its host; a fight after 60 s
of silence.

## Testing

`python3 test_server.py` starts a server on 127.0.0.1 with an empty state folder and goes through registering,
signing in, the remembered device, another device, hosting and joining, and a ban. It prints ALL OK.
