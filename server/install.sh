#!/bin/sh
# Installs (or updates) the Fight Night Round 2 online server on a Linux box with systemd (Ubuntu, Debian...).
# Run as root from this folder:   sudo sh install.sh "My Server Name" [port]
set -eu
NAME="${1:-Fight Night Round 2 server}"
PORT="${2:-41960}"

# python3 and its cryptography package (player accounts and encryption)
python3 -c "import cryptography" 2>/dev/null || { apt-get update && apt-get install -y python3 python3-cryptography; }
id fn2 >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin fn2
install -d -m 755 /opt/fn2-server
install -m 755 fn2_server.py /opt/fn2-server/fn2_server.py
install -m 644 fn2_accounts.py fn2_pages.py blocked_names.txt /opt/fn2-server/

# the name and port (other settings in the file are kept)
touch /etc/fn2-server.env
sed -i '/^FN2_SERVER_NAME=/d; /^FN2_SERVER_PORT=/d' /etc/fn2-server.env
printf 'FN2_SERVER_NAME=%s\nFN2_SERVER_PORT=%s\n' "$NAME" "$PORT" >> /etc/fn2-server.env

# the email service's settings and password: only root reads this file (see README.md, "Email")
[ -f /etc/fn2-server-mail.env ] || printf '# FN2_MAIL=smtp\n# FN2_MAIL_HOST=\n# FN2_MAIL_PORT=587\n# FN2_MAIL_USER=\n# FN2_MAIL_PASSWORD=\n# FN2_MAIL_FROM=\n# FN2_SERVER_SUPPORT=\n' > /etc/fn2-server-mail.env
chmod 600 /etc/fn2-server-mail.env

install -m 644 fn2-server.service /etc/systemd/system/fn2-server.service
systemctl daemon-reload
systemctl enable fn2-server >/dev/null
# the files the server hands out over HTTP (fn2_server.py Files): the launcher's update feed goes in www/updates
install -d -o fn2 -m 755 /var/lib/fn2-server/www /var/lib/fn2-server/www/updates
systemctl restart fn2-server

# fn2-invite: invite codes, run as the service's user so the server can read the file
cat > /usr/local/bin/fn2-invite <<'EOF2'
#!/bin/sh
# fn2-invite new --note "who"  |  fn2-invite list  |  fn2-invite revoke CODE
exec runuser -u fn2 -- /usr/bin/python3 /opt/fn2-server/fn2_server.py invite "$@"
EOF2
chmod 755 /usr/local/bin/fn2-invite

# fn2-account: player accounts (list, new, role, ban, unban, code, remove)
cat > /usr/local/bin/fn2-account <<'EOF2'
#!/bin/sh
# fn2-account list | new EMAIL NICK [--role owner] | role EMAIL owner|admin|player | ban EMAIL [--reason ".."] |
#             unban EMAIL | code EMAIL | remove EMAIL
exec runuser -u fn2 -- /usr/bin/python3 /opt/fn2-server/fn2_server.py account "$@"
EOF2
chmod 755 /usr/local/bin/fn2-account

# daily backups of the accounts, invites, pages, key and settings into /var/backups/fn2-server (fn2_backup.py), the
# last 14 kept; fn2-backup makes one now
install -m 755 fn2_backup.py /opt/fn2-server/fn2_backup.py
cat > /usr/local/bin/fn2-backup <<'EOF2'
#!/bin/sh
# /etc/fn2-backup.env (optional): FN2_BACKUPS_REMOTE=remote:folder copies each backup off the server with rclone
set -a; [ -f /etc/fn2-backup.env ] && . /etc/fn2-backup.env; set +a
exec /usr/bin/python3 /opt/fn2-server/fn2_backup.py "$@"
EOF2
chmod 755 /usr/local/bin/fn2-backup
cat > /etc/systemd/system/fn2-backup.service <<'EOF2'
[Unit]
Description=Fight Night Round 2 server backup
Wants=network-online.target
After=network-online.target
[Service]
Type=oneshot
EnvironmentFile=-/etc/fn2-backup.env
ExecStart=/usr/bin/python3 /opt/fn2-server/fn2_backup.py
EOF2
cat > /etc/systemd/system/fn2-backup.timer <<'EOF2'
[Unit]
Description=Fight Night Round 2 server backup, daily
[Timer]
OnCalendar=*-*-* 04:30:00
RandomizedDelaySec=15min
Persistent=true
[Install]
WantedBy=timers.target
EOF2
systemctl daemon-reload
systemctl enable --now fn2-backup.timer >/dev/null

# the firewall: open the game's UDP port (and keep SSH open) where ufw is in use
if command -v ufw >/dev/null && ufw status | grep -q "Status: active"; then
    ufw allow "$PORT/udp" >/dev/null
    # files for the game's launcher (its signed update feed, in /var/lib/fn2-server/www/updates) on the same port, TCP
    ufw allow "$PORT/tcp" >/dev/null
fi
echo "fn2-server is running on UDP port $PORT as \"$NAME\". Logs: journalctl -u fn2-server -f"
echo "Players register in the game (email, nickname, then the FN code emailed to them). Accounts: fn2-account list"
echo "Email sending is set in /etc/fn2-server-mail.env (until then FN codes only appear in the log)."
