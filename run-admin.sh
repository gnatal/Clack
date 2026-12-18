#!/usr/bin/env bash
# Try the Part 21 Admin Console by hand: a throwaway hub plus three clients
# (alice, bob, carol), each with its own data directory and no keychain.
#
#   ./run-admin.sh                 fresh hub in /tmp/clack-try
#   ./run-admin.sh --legal-hold    same, with the legal-hold shield badge
#   ./run-admin.sh --keep          reuse the previous hub's data
#   ./run-admin.sh --no-build      skip the rebuild of build/debug
#
# Environment: CLACK_TRY_DIR (default /tmp/clack-try), CLACK_PORT (7200),
# CLACK_ADMIN_PORT (9200). Ctrl+C stops the hub and every client.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD="$ROOT/build/debug"
DIR="${CLACK_TRY_DIR:-/tmp/clack-try}"
PORT="${CLACK_PORT:-7200}"
ADMIN_PORT="${CLACK_ADMIN_PORT:-9200}"
KEEP=0
SHOULD_BUILD=1
HUB_EXTRA=()

for arg in "$@"; do
    case "$arg" in
        --keep)       KEEP=1 ;;
        --no-build)   SHOULD_BUILD=0 ;;
        --legal-hold) HUB_EXTRA+=(--legal-hold true) ;;
        -h|--help)    sed -n '2,11p' "$0"; exit 0 ;;
        *)            echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done

cd "$ROOT"
if [[ "$SHOULD_BUILD" -eq 1 ]]; then
    if [[ ! -f "$BUILD/CMakeCache.txt" ]]; then
        echo "==> configuring (debug)"
        cmake --preset debug >/dev/null
    fi
    echo "==> building (debug)"
    cmake --build --preset debug --target clack clack_server
fi
for exe in clack clack_server; do
    [[ -x "$BUILD/$exe" ]] || { echo "missing $BUILD/$exe (run without --no-build)" >&2; exit 1; }
done

if nc -z 127.0.0.1 "$PORT" 2>/dev/null; then
    echo "port $PORT is already in use (another hub?). Set CLACK_PORT." >&2
    exit 1
fi

# Only ever delete the directory this script made.
if [[ "$KEEP" -eq 0 && -d "$DIR" ]]; then
    if [[ ! -f "$DIR/.clack-try" ]]; then
        echo "$DIR exists and was not made by this script; refusing to delete it." >&2
        exit 1
    fi
    rm -rf "$DIR"
fi
mkdir -p "$DIR"
touch "$DIR/.clack-try"

PIDS=()

any_alive() {
    local pid
    for pid in "${PIDS[@]:-}"; do
        [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null && return 0
    done
    return 1
}

# Runs once: ask everything to quit, give it 3 s, then force it, then exit.
# (A trap that returns lets the script carry on, so every Ctrl+C ran the
# cleanup again; and a bare `wait` hung on a client that ignored SIGTERM.)
cleanup() {
    trap - EXIT INT TERM
    echo
    echo "==> stopping"
    local pid
    for pid in "${PIDS[@]:-}"; do
        [[ -n "$pid" ]] && kill -TERM "$pid" 2>/dev/null || true
    done
    for _ in $(seq 1 30); do
        any_alive || break
        sleep 0.1
    done
    for pid in "${PIDS[@]:-}"; do
        if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then
            echo "    pid $pid did not quit; killing it"
            kill -KILL "$pid" 2>/dev/null || true
        fi
    done
    echo "Data kept in $DIR (run with --keep to reuse it)."
    exit 0
}
trap cleanup EXIT INT TERM

echo "==> hub on 127.0.0.1:$PORT (admin/SCIM on 127.0.0.1:$ADMIN_PORT), log: $DIR/hub.log"
(cd "$DIR" && exec "$BUILD/clack_server" --local --port "$PORT" --registration open \
    --db hub.db --blob-dir blobs --seg-dir segments --admin-port "$ADMIN_PORT" \
    ${HUB_EXTRA[@]+"${HUB_EXTRA[@]}"}) >"$DIR/hub.log" 2>&1 &
PIDS+=($!)

for _ in $(seq 1 50); do
    nc -z 127.0.0.1 "$PORT" 2>/dev/null && break
    sleep 0.1
done
if ! nc -z 127.0.0.1 "$PORT" 2>/dev/null; then
    echo "the hub did not start; see $DIR/hub.log" >&2
    exit 1
fi

start_client() {
    local name="$1"
    "$BUILD/clack" --name "$name" --server "127.0.0.1:$PORT" \
        --data-dir "$DIR/$name" --no-keychain >"$DIR/$name.log" 2>&1 &
    PIDS+=($!)
    echo "    started $name (log: $DIR/$name.log)"
}

echo "==> alice (the first account becomes the Owner)"
start_client alice
echo
echo "Create alice's account in her window first, then press Enter to start bob and carol."
read -r _
start_client bob
start_client carol

cat <<EOF

Things to try (details: documentation/enterprise_self_hosting.md):
  * alice: sidebar footer -> Admin Console -> Users -> make bob an Admin
  * bob:   try to demote or deactivate alice (refused)
  * alice: create #announcements, Channels -> posting "Managers only"; carol can't post
  * carol: right-click a message -> Report message; alice sees it under Moderation
  * bob:   Users -> deactivate carol (she is signed out and can't sign in again)
  * alice: Audit tab; Storage -> Export workspace (ZIP in $DIR/hub.db-exports/)

Server checks (in another terminal):
  $BUILD/clack_server --db $DIR/hub.db --verify-audit
  $BUILD/clack_server --verify-export $DIR/hub.db-exports/<file>.zip

Press Ctrl+C to stop everything.
EOF

wait
