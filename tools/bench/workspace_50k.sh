#!/usr/bin/env bash
# Part 22 benchmark: cold start, memory and idle CPU of the desktop client on
# a 50,000-message workspace (documentation/benchmarks.md).
#
#   tools/bench/workspace_50k.sh [build-dir] [messages]
#
# Runs on macOS, Linux (desktop or headless via xvfb-run) and Windows (MSYS2
# UCRT64 shell). Everything lives in a temporary directory removed on exit;
# nothing touches your own accounts, keychain or hub.
set -euo pipefail

build_dir="${1:-build/release}"
messages="${2:-50000}"
bots=50
per_bot=$(( (messages + bots - 1) / bots ))
port=7290

os="$(uname -s)"
exe=""
case "${os}" in
    MINGW* | MSYS* | CYGWIN*) exe=".exe" ;;
esac

work="$(mktemp -d)"
work_native="${work}"
if [ -n "${exe}" ] && command -v cygpath > /dev/null 2>&1; then
    work_native="$(cygpath -m "${work}")"
fi

hub_pid=""
cleanup() {
    if [ -n "${hub_pid}" ]; then
        kill "${hub_pid}" 2> /dev/null || true
        wait "${hub_pid}" 2> /dev/null || true
    fi
    rm -rf "${work}"
}
trap cleanup EXIT

display_prefix=()
if [ "${os}" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run > /dev/null 2>&1; then
        display_prefix=(xvfb-run -a -s "-screen 0 1280x800x24")
        echo "note: no DISPLAY/WAYLAND_DISPLAY set; using xvfb-run (headless software rendering)"
    else
        export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-offscreen}"
        echo "note: no DISPLAY/WAYLAND_DISPLAY set; using SDL_VIDEODRIVER=${SDL_VIDEODRIVER}"
    fi
fi

echo "=== machine: $(uname -srm) ==="

"${build_dir}/clack_server${exe}" --port "${port}" --bind 127.0.0.1 --registration open \
    --db "${work_native}/hub.db" --blob-dir "${work_native}/blobs" --seg-dir "${work_native}/segments" \
    --rate-burst 100000 --rate-per-sec 100000 --register-burst 1000 --register-per-sec 1000 \
    > "${work}/hub.log" 2>&1 &
hub_pid=$!
sleep 1

echo "seeding ${messages} messages (${bots} bots x ${per_bot})..."
"${build_dir}/clack_loadgen${exe}" --server "127.0.0.1:${port}" --bots "${bots}" --channels 1 \
    --interval-ms 1 --messages "${per_bot}" --prefix bench > "${work}/loadgen.log" 2>&1
tail -n 2 "${work}/loadgen.log"

echo "--- cold start (welcome screen, empty data dir) ---"
for i in 1 2 3; do
    ${display_prefix[@]+"${display_prefix[@]}"} "${build_dir}/clack${exe}" --bench-startup --no-keychain \
        --data-dir "${work_native}/welcome-${i}" 2>&1 | grep "bench-startup"
done

# The bots' password is LG_PASSWORD in tools/loadgen.c (throwaway accounts).
password="loadgen-bot-password"
client=(${display_prefix[@]+"${display_prefix[@]}"} "${build_dir}/clack${exe}" --name bench-b0 --server "127.0.0.1:${port}"
        --channel bench-0 --no-keychain --password-stdin --data-dir "${work_native}/client")

echo "--- memory once the 50k-message channel is synced (20 s) + 10 s idle CPU ---"
printf '%s\n' "${password}" | "${client[@]}" --bench-memory 20 --bench-idle 10 2>&1 | grep -E "bench-memory|bench-idle"

echo "--- cold start (signed in, cached history) ---"
for _ in 1 2 3; do
    printf '%s\n' "${password}" | "${client[@]}" --bench-startup 2>&1 | grep "bench-startup"
done
