#!/bin/sh
# Installs (or updates) the Fight Night Round 2 online server on a Linux box with systemd (Ubuntu, Debian...).
# Run as root from this folder:   sudo sh install.sh "My Server Name" [port]
set -eu
NAME="${1:-Fight Night Round 2 server}"
PORT="${2:-41960}"

command -v python3 >/dev/null || { apt-get update && apt-get install -y python3; }
id fn2 >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin fn2
install -d -m 755 /opt/fn2-server
install -m 755 fn2_server.py /opt/fn2-server/fn2_server.py

cat > /etc/fn2-server.env <<EOF
FN2_SERVER_NAME=$NAME
FN2_SERVER_PORT=$PORT
EOF

install -m 644 fn2-server.service /etc/systemd/system/fn2-server.service
systemctl daemon-reload
systemctl enable fn2-server >/dev/null
systemctl restart fn2-server

# fn2-invite: invite codes, run as the service's user so the server can read the file
cat > /usr/local/bin/fn2-invite <<'EOF2'
#!/bin/sh
# fn2-invite new --note "who"  |  fn2-invite list  |  fn2-invite revoke CODE
exec runuser -u fn2 -- /usr/bin/python3 /opt/fn2-server/fn2_server.py invite "$@"
EOF2
chmod 755 /usr/local/bin/fn2-invite

# the firewall: open the game's UDP port (and keep SSH open) where ufw is in use
if command -v ufw >/dev/null && ufw status | grep -q "Status: active"; then
    ufw allow "$PORT/udp" >/dev/null
fi
echo "fn2-server is running on UDP port $PORT as \"$NAME\" (invite codes needed). Logs: journalctl -u fn2-server -f"
echo "Make a player's invite code: fn2-invite new --note \"their name\""
