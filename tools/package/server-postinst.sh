#!/bin/sh
# After installing or upgrading the clack-server .deb or .rpm. A new install
# is not started: the operator sets the name and TLS first.
set -e
[ -d /run/systemd/system ] || exit 0
systemctl daemon-reload || true
if systemctl is-active --quiet clack-server.service; then
    systemctl restart clack-server.service || true
elif ! systemctl is-enabled --quiet clack-server.service 2> /dev/null; then
    echo "Edit /etc/clack/clack-server.toml, then: systemctl enable --now clack-server clack-backup.timer"
fi
