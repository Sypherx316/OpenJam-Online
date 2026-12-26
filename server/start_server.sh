#!/bin/sh
# Server for playing over the internet, with accounts. Usage: sh start_server.sh <server public IP>
cd "$(dirname "$0")" || exit 1
[ -n "$1" ] || { echo "Usage: sh start_server.sh <public IP>"; exit 1; }
nohup python3 -u openjam_server.py --ip "$1" --accounts --multi-tunnel > server.log 2>&1 < /dev/null &
echo $! > server.pid
sleep 3
tail -n 6 server.log
echo "Invitation code: $(cat invite.txt)"
