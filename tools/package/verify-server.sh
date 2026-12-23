#!/usr/bin/env bash
# Installs one server artifact on this machine and checks that it works. Run
# as root in a clean container:
#
#   docker run --rm -v "$PWD:/src" -w /src debian:trixie \
#       bash tools/package/verify-server.sh dist/clack-server_<version>_amd64.deb
#
# Takes a .deb (Debian/Ubuntu), an .rpm (Fedora) or a .tar.gz (any).
set -euo pipefail

artifact="$(realpath "${1:?usage: verify-server.sh <artifact>}")"
work="$(mktemp -d)"
server_pid=""
cleanup() {
    [ -z "${server_pid}" ] || kill "${server_pid}" 2> /dev/null || true
    rm -rf "${work}"
}
trap cleanup EXIT

echo "== install"
backup=/usr/lib/clack/clack-backup.sh
config=/etc/clack/clack-server.toml
case "${artifact}" in
    *.deb) dpkg -i "${artifact}"; dpkg -L clack-server > "${work}/files" ;;
    *.rpm) rpm -i "${artifact}"; rpm -ql clack-server > "${work}/files" ;;
    *.tar.gz)
        tar -C "${work}" -xzf "${artifact}"
        tree="$(echo "${work}"/clack-server-*)"
        PATH="${tree}:${PATH}"
        backup="${tree}/deploy/clack-backup.sh"
        config="${tree}/deploy/clack-server.toml.example"
        ;;
    *) echo "unknown artifact type: ${artifact}" >&2; exit 2 ;;
esac
if [[ "${artifact}" != *.tar.gz ]]; then
    # Listed, not read: container images are often set to skip documentation.
    grep -qx /usr/share/doc/clack/self_hosting.md "${work}/files"
    grep -q '^ExecStart=/usr/bin/clack_server ' /usr/lib/systemd/system/clack-server.service
    grep -q "^ExecStart=${backup} " /usr/lib/systemd/system/clack-backup.service
fi

echo "== server answers /healthz with the shipped configuration"
clack_server --version
clack_export --help > /dev/null 2>&1 || [ $? -eq 2 ]
export CLACK_DB="${work}/state/clack.db" CLACK_BLOB_DIR="${work}/state/blobs" CLACK_SEGMENT_DIR="${work}/state/segments"
mkdir -p "${work}/state" "${work}/backups"
clack_server --config "${config}" > "${work}/server.log" 2>&1 &
server_pid=$!
is_healthy=0
for _ in $(seq 1 50); do
    if exec 3<> /dev/tcp/127.0.0.1/9200; then
        printf 'GET /healthz HTTP/1.0\r\n\r\n' >&3
        if grep -q '"status":"ok"' <&3; then is_healthy=1; fi
        exec 3>&-
    fi 2> /dev/null
    [ "${is_healthy}" = 0 ] || break
    sleep 0.2
done
[ "${is_healthy}" = 1 ] || { cat "${work}/server.log"; exit 1; }
grep -Eq '[A-Z0-9]{5}(-[A-Z0-9]{5}){3}' "${work}/server.log"

echo "== backup rotation"
for day in 01 02 03; do
    mkdir "${work}/backups/clack-202001${day}T000000Z"
done
mkdir "${work}/backups/mine"
CLACK_BACKUP_DIR="${work}/backups" CLACK_BACKUP_KEEP=2 "${backup}" --config "${config}"
[ ! -e "${work}/backups/clack-20200101T000000Z" ]
[ ! -e "${work}/backups/clack-20200102T000000Z" ]
[ -d "${work}/backups/clack-20200103T000000Z" ]
[ -d "${work}/backups/mine" ]
[ "$(find "${work}/backups" -name MANIFEST | wc -l)" -eq 1 ]
[ -z "$(find "${work}/backups" -name '*.partial')" ]
echo "verify: $(basename "${artifact}") ok"
