#!/bin/sh
# Installs (or updates) SERVER OPENJAM on a rented Ubuntu or Debian Linux server.
# Usage, as root from the folder with the files:  sh install_vps.sh [public IP]
# Running it again updates the program and keeps the accounts and the invitation code.
set -e
DIR=/opt/openjam
cd "$(dirname "$0")"

[ "$(id -u)" = 0 ] || { echo "It must be run as root."; exit 1; }
command -v python3 >/dev/null || { apt-get update && apt-get install -y python3; }

IP="$1"
[ -n "$IP" ] || IP=$(ip -4 route get 1.1.1.1 | sed -n 's/.* src \([0-9.]*\).*/\1/p')
case "$IP" in
  ""|10.*|192.168.*|172.1[6-9].*|172.2[0-9].*|172.3[01].*|100.6[4-9].*|100.[7-9][0-9].*|100.1[01][0-9].*|100.12[0-7].*)
    echo "Could not find out the public IP. Usage: sh install_vps.sh <public IP>"; exit 1;;
esac

id openjam >/dev/null 2>&1 || useradd --system --home-dir "$DIR" --shell /usr/sbin/nologin openjam
mkdir -p "$DIR"
cp openjam_server.py blaze.py relay.py accounts.py voice.py i18n.py "$DIR/"
chown -R openjam:openjam "$DIR"
chmod 700 "$DIR"

cat > /etc/systemd/system/openjam.service <<EOF
[Unit]
Description=SERVER OPENJAM
After=network-online.target
Wants=network-online.target

[Service]
User=openjam
WorkingDirectory=$DIR
ExecStart=/usr/bin/python3 -u openjam_server.py --ip $IP --accounts --multi-tunnel
# the full log stays in $DIR/captura.log (rotates by itself)
StandardOutput=null
Restart=always
RestartSec=5
NoNewPrivileges=true
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true
ReadWritePaths=$DIR

[Install]
WantedBy=multi-user.target
EOF

# If the system firewall is on, open the ports (the provider's one is opened on its web page).
if command -v ufw >/dev/null && ufw status | grep -q "Status: active"; then
  for p in 36000 42124 42128 8008 8999 9988 10443 17502; do ufw allow $p/tcp >/dev/null; done
  for p in 3659 3661; do ufw allow $p/udp >/dev/null; done
fi

# Oracle Cloud images ship iptables rules that reject everything but SSH: open ports before those.
if command -v iptables >/dev/null && iptables -S INPUT | grep -q -- '-j REJECT'; then
  open_port() { iptables -C INPUT -p "$1" --dport "$2" -j ACCEPT 2>/dev/null || iptables -I INPUT -p "$1" --dport "$2" -j ACCEPT; }
  for p in 36000 42124 42128 8008 8999 9988 10443 17502; do open_port tcp $p; done
  for p in 3659 3661; do open_port udp $p; done
  if command -v netfilter-persistent >/dev/null; then netfilter-persistent save >/dev/null
  else echo "WARNING: the network rules were not saved; after a reboot, run this installer again."; fi
fi

systemctl daemon-reload
systemctl enable openjam >/dev/null 2>&1
systemctl restart openjam
sleep 4
if ! systemctl is-active --quiet openjam || ! [ -f "$DIR/invite.txt" ]; then
  echo "THE SERVER DID NOT START:"; journalctl -u openjam -n 30 --no-pager; exit 1
fi
echo
echo "DONE. Server running."
echo "Page to create accounts:    http://$IP:36000/web"
echo "Invitation code:            $(cat "$DIR/invite.txt")"
