# Fight Night Round 2 online server

A small server for online fights: it gives a host a four-letter code, tells a joiner where the host is, and helps
the two games connect to each other directly (UDP hole punching). When a direct connection can't be made (strict
routers, some mobile networks), it forwards the fight's packets between them (the relay).

The game is not tied to any server. Players type a server's address in the game (ONLINE in the title menu's
ONLINE / LAN / QUIT row); the game asks the server its name and keeps it in `servers.txt` beside the game, so a
player can keep several servers and pick one each time.

It is one Python file with no dependencies, so anyone can run one.

## What it needs

- Any Linux box with Python 3.8 or newer and systemd (the smallest VPS plan is plenty: 1 vCPU, 512 MB to 1 GB).
- One UDP port open to the internet, 41960 unless you pick another.
- About 10 KB/s each way for a relayed fight (most fights connect directly and cost the server nothing).

## Install (Ubuntu or Debian)

Copy this folder to the server, then as root:

```sh
sudo sh install.sh "My Server Name"          # or: sudo sh install.sh "My Server Name" 41960
```

That makes a `fn2` system user, copies the server to `/opt/fn2-server`, writes `/etc/fn2-server.env` (name and port),
and starts the `fn2-server` systemd service, which restarts on its own and at boot. Running it again updates it.

Check on it with `systemctl status fn2-server` and `journalctl -u fn2-server -f`.

## Invite codes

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

For a public server anyone can use, add `FN2_SERVER_OPEN=1` to `/etc/fn2-server.env` and restart it
(`systemctl restart fn2-server`).

Invite codes keep strangers out of the server's game features; they don't stop a flood of traffic aimed at the
server's address (a DDoS). For that, use your provider's DDoS protection or firewall.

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
