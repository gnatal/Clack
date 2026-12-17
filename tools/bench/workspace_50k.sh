#!/usr/bin/env bash
# Part 22 benchmark: cold start and memory of the desktop client on a
# 50,000-message workspace (documentation/benchmarks.md).
#
#   tools/bench/workspace_50k.sh [build-dir] [messages]
#
# 1. Starts a throwaway hub (temporary directory, port 7290, open
#    registration, rate limits lifted for the seeding bots).
# 2. clack_loadgen: 50 bots post `messages` (default 50000) into one channel.
# 3. Runs the client signed in as the first bot (--password-stdin, no
#    keychain): --bench-startup three times, then --bench-memory after the
#    channel has synced and the feed settled.
#
# Everything lives in a temporary directory removed on exit; nothing touches
# your own accounts, keychain or hub.
set -euo pipefail

build_dir="${1:-build/release}"
messages="${2:-50000}"
bots=50
per_bot=$(( (messages + bots - 1) / bots ))
port=7290
work="$(mktemp -d)"
hub_pid=""
cleanup() {
    if [ -n "${hub_pid}" ]; then
        kill "${hub_pid}" 2> /dev/null || true
        wait "${hub_pid}" 2> /dev/null || true
    fi
    rm -rf "${work}"
}
trap cleanup EXIT

"${build_dir}/clack_server" --port "${port}" --bind 127.0.0.1 --registration open \
    --db "${work}/hub.db" --blob-dir "${work}/blobs" --seg-dir "${work}/segments" \
    --rate-burst 100000 --rate-per-sec 100000 --register-burst 1000 --register-per-sec 1000 \
    > "${work}/hub.log" 2>&1 &
hub_pid=$!
sleep 1

echo "seeding ${messages} messages (${bots} bots x ${per_bot})..."
"${build_dir}/clack_loadgen" --server "127.0.0.1:${port}" --bots "${bots}" --channels 1 \
    --interval-ms 1 --messages "${per_bot}" --prefix bench > "${work}/loadgen.log" 2>&1
tail -n 2 "${work}/loadgen.log"

# The bots' password is LG_PASSWORD in tools/loadgen.c (throwaway accounts).
password="loadgen-bot-password"
client=("${build_dir}/clack" --name bench-b0 --server "127.0.0.1:${port}" --channel bench-0 --no-keychain
        --password-stdin --data-dir "${work}/client")

echo "--- memory once the 50k-message channel is synced (20 s) ---"
printf '%s\n' "${password}" | "${client[@]}" --bench-memory 20 2>&1 | grep "bench-memory"
echo "--- cold start (signed in, cached history) ---"
for _ in 1 2 3; do
    printf '%s\n' "${password}" | "${client[@]}" --bench-startup 2>&1 | grep "cold-start"
done
