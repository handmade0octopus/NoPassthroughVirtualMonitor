#!/bin/bash
# Run locally as root after extracting Moonlight to /opt/npvm/moonlight.
set -euo pipefail
cd "$(dirname "$0")"
[[ $EUID == 0 && $# -ge 2 && $# -le 3 ]] || {
    echo "Usage (root): $0 RECEIVER_IPV4 SENDER_IPV4 [TCP_PORT]" >&2
    exit 2
}
port=${3:-47992}
python3 - "$1" "$2" "$port" <<'PY'
from ipaddress import IPv4Address
import sys
receiver, sender, port = sys.argv[1:]
for ip in map(IPv4Address, (receiver, sender)):
    if ip.is_unspecified or ip.is_multicast or ip.is_loopback:
        sys.exit("Use the LAN addresses of the receiver and sender")
if sender == receiver or not port.isdecimal() or not 1024 <= int(port) <= 65535:
    sys.exit("Invalid peer or port")
compile(open("control.py").read(), "control.py", "exec")
PY
bash -n display
bash -n setup-code
for tool in openssl xinit xauth mcookie xrandr xset matchbox-window-manager amixer xvfb-run pkill chvt; do
    command -v "$tool" >/dev/null || { echo "Missing tool: $tool" >&2; exit 1; }
done
[[ -x /opt/npvm/moonlight/AppRun && -x /usr/lib/xorg/Xorg ]] || {
    echo 'Install Xorg and extract Moonlight under /opt/npvm/moonlight first.' >&2
    exit 1
}
if systemctl is-active --quiet npvm.service npvm-display.service; then
    echo 'Disconnect the receiver before upgrading.' >&2
    exit 1
fi
if ! id npvm >/dev/null 2>&1; then
    useradd --system --user-group --home-dir /var/lib/npvm --shell /usr/sbin/nologin \
        --groups audio,video,render npvm
fi
[[ $(getent passwd npvm | cut -d: -f6) == /var/lib/npvm && $(id -u npvm) != 0 ]]
install -d -m 0700 -o npvm -g npvm /var/lib/npvm
install -d -m 0700 /etc/npvm
install -d -m 0755 /opt/npvm
if [[ ! -e /etc/npvm/display.conf ]]; then
    install -m 0600 display.example.conf /etc/npvm/display.conf
fi
if [[ ! -e /etc/X11/npvm.conf ]]; then
    echo '# Optional input rules for this display session only.' > /etc/X11/npvm.conf
fi
umask 077
if [[ ! -e /etc/npvm/server.key && ! -e /etc/npvm/server.crt ]]; then
    openssl req -x509 -newkey rsa:3072 -nodes -days 3650 -subj /CN=npvm-receiver \
        -keyout /etc/npvm/server.key -out /etc/npvm/server.crt
fi
if [[ ! -e /etc/npvm/token ]]; then openssl rand -hex 32 > /etc/npvm/token; fi
[[ -s /etc/npvm/server.key && -s /etc/npvm/server.crt && -s /etc/npvm/token ]]
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
sed -e "s/@ADDRESS@/$1/" -e "s/@SENDER@/$2/" -e "s/@PORT@/$port/" npvm.socket.in > "$stage/npvm.socket"
install -m 0755 display setup-code /opt/npvm/
install -m 0644 control.py /opt/npvm/control.py
systemd-analyze verify "$stage/npvm.socket" npvm.service npvm-display.service
printf 'SENDER=%s\n' "$2" > /etc/npvm/peer.conf
install -m 0644 "$stage/npvm.socket" npvm.service npvm-display.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable npvm.socket
systemctl restart npvm.socket
echo 'Listener installed. Set /etc/npvm/display.conf and import the output of /opt/npvm/setup-code on the sender.'
