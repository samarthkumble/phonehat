#!/usr/bin/env bash
# Start the PhoneHAT spike: makes a self-signed certificate once, then serves on port 8443.
set -e
cd "$(dirname "$0")"
command -v python3 >/dev/null && python3 -c "import websockets" 2>/dev/null || sudo apt install -y python3-websockets openssl
[ -f cert.pem ] || openssl req -x509 -newkey rsa:2048 -nodes -keyout key.pem -out cert.pem -days 30 -subj "/CN=phonehat" 2>/dev/null
echo "Laptop addresses (open https://<one of these>:8443 on your phone):"
ip -4 -brief addr | awk '$1!="lo"{print "  "$1"  "$3}'
python3 bridge.py
