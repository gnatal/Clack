#!/bin/sh
# Takes one verified clack_server backup and deletes the oldest ones.
#
#   clack-backup.sh [clack_server settings, e.g. --config /etc/clack/clack-server.toml]
#
#   CLACK_BACKUP_DIR    where backups go         (default /var/lib/clack-backups)
#   CLACK_BACKUP_KEEP   how many to keep         (default 14)
#   CLACK_SERVER_BIN    the server binary        (default clack_server)
#
# Safe while the server runs. Run daily by clack-backup.timer; in Docker,
#   docker compose exec -T clack clack-backup
# Nothing old is deleted unless the new backup was written and verified.
set -eu
umask 077

dir="${CLACK_BACKUP_DIR:-/var/lib/clack-backups}"
keep="${CLACK_BACKUP_KEEP:-14}"
server="${CLACK_SERVER_BIN:-clack_server}"

case "${keep}" in
    '' | 0* | *[!0-9]*) echo "CLACK_BACKUP_KEEP must be a whole number, 1 or more" >&2; exit 2 ;;
esac
[ -d "${dir}" ] || { echo "backup directory ${dir} does not exist" >&2; exit 2; }

name="clack-$(date -u +%Y%m%dT%H%M%SZ)"
partial="${dir}/${name}.partial"
[ ! -e "${dir}/${name}" ] || { echo "${dir}/${name} already exists" >&2; exit 1; }
trap 'rm -rf "${partial}"' EXIT
trap 'exit 1' HUP INT TERM

"${server}" "$@" --backup "${partial}"
"${server}" --verify-backup "${partial}"
mv "${partial}" "${dir}/${name}"
echo "backup: ${dir}/${name}"

# Only names this script writes, oldest first (the timestamp sorts by time).
list_backups() {
    for path in "${dir}"/clack-[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]T[0-9][0-9][0-9][0-9][0-9][0-9]Z; do
        [ ! -d "${path}" ] || printf '%s\n' "${path}"
    done
}
excess=$(($(list_backups | wc -l) - keep))
if [ "${excess}" -gt 0 ]; then
    list_backups | head -n "${excess}" | while IFS= read -r old; do
        rm -rf "${old}"
        echo "deleted: ${old}"
    done
fi
