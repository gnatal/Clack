#!/bin/sh
# Runs the Linux screen sharing test against a private D-Bus session and a
# real PipeWire daemon. The desktop portal is played by the test itself.
#
#   tools/ci/screen_share.sh <build-dir>
set -eu

build_dir="${1:?usage: screen_share.sh <build-dir>}"
if [ -z "${CLACK_IN_BUS:-}" ]; then
    CLACK_IN_BUS=1 exec dbus-run-session -- "$0" "$@"
fi

XDG_RUNTIME_DIR="$(mktemp -d)"
export XDG_RUNTIME_DIR
pipewire > "${XDG_RUNTIME_DIR}/pipewire.log" 2>&1 &
pipewire_pid=$!
wireplumber > "${XDG_RUNTIME_DIR}/wireplumber.log" 2>&1 &
wireplumber_pid=$!
trap 'kill ${wireplumber_pid} ${pipewire_pid} 2> /dev/null || true; rm -rf "${XDG_RUNTIME_DIR}"' EXIT

tries=0
until wpctl status > /dev/null 2>&1; do
    tries=$((tries + 1))
    if [ "${tries}" -ge 50 ]; then
        cat "${XDG_RUNTIME_DIR}"/*.log
        exit 1
    fi
    sleep 0.2
done
# Exit code 77 means "skipped", which is a failure here.
"${build_dir}/test_screen_share_linux"
