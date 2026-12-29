#!/bin/sh
# Runs the Wayland idle time test inside a headless Sway: no screen, GPU or
# input devices are needed. wtype presses the keys.
#
#   tools/ci/idle_wayland.sh <build-dir>
set -eu

build_dir="$(cd "${1:?usage: idle_wayland.sh <build-dir>}" && pwd)"
unset DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS
XDG_RUNTIME_DIR="$(mktemp -d)"
export XDG_RUNTIME_DIR
export SWAYSOCK="${XDG_RUNTIME_DIR}/sway.sock"
export WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman
printf 'xwayland disable\n' > "${XDG_RUNTIME_DIR}/config"
sway -c "${XDG_RUNTIME_DIR}/config" > "${XDG_RUNTIME_DIR}/sway.log" 2>&1 &
sway_pid=$!
trap 'kill ${sway_pid} 2> /dev/null || true; rm -rf "${XDG_RUNTIME_DIR}"' EXIT

tries=0
until swaymsg -t get_version > /dev/null 2>&1; do
    tries=$((tries + 1))
    if [ "${tries}" -ge 50 ]; then
        cat "${XDG_RUNTIME_DIR}/sway.log"
        exit 1
    fi
    sleep 0.2
done
WAYLAND_DISPLAY="$(cd "${XDG_RUNTIME_DIR}" && ls -d wayland-* | grep -v lock | head -n 1)"
export WAYLAND_DISPLAY
# Exit code 77 means "skipped", which is a failure here.
"${build_dir}/test_idle_wayland"
