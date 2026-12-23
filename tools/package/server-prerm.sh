#!/bin/sh
# Before the package is removed (not upgraded): stop and disable the units.
# /var/lib/clack and the backups stay. dpkg passes "remove", rpm passes 0.
set -e
case "${1:-}" in
    remove | 0) ;;
    *) exit 0 ;;
esac
[ -d /run/systemd/system ] || exit 0
systemctl disable --now clack-backup.timer clack-server.service || true
