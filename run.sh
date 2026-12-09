#!/usr/bin/env bash
# Builds Clack, starts a local hub and opens one client per user (alice and
# bob by default). Closing every client window, or pressing Ctrl+C here,
# stops everything.
#
#   ./run.sh                      debug build (ASan + UBSan), alice and bob
#   ./run.sh carol dave erin      other users (any number)
#   ./run.sh --release            optimised build
#   ./run.sh --no-build --port 7300
#   ./run.sh --no-keychain        no keychain popups (throwaway sessions, see below)
#
# Each user keeps their local cache in <name>.db in the repository root, so
# history survives between runs. The hub keeps clack-server.db. Logs go to
# build/run-logs/.
#
# --no-keychain is for quick tests. Clients never touch the macOS keychain,
# so there are no popups, but each launch asks for the password, re-downloads
# history and creates a new E2EE identity (peers see "KEY CHANGED"). Caches
# then live in build/run-nokeychain/, so your normal <name>.db files are
# left alone.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
PRESET="debug"
PORT=7200
SHOULD_BUILD=1
USE_KEYCHAIN=1
USERS=()

usage() {
    sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'
    exit "${1:-0}"
}

while [ $# -gt 0 ]; do
    case "$1" in
        --release)  PRESET="release" ;;
        --debug)    PRESET="debug" ;;
        --no-build) SHOULD_BUILD=0 ;;
        --no-keychain) USE_KEYCHAIN=0 ;;
        --port)
            [ $# -ge 2 ] || { echo "--port needs a value" >&2; exit 2; }
            PORT="$2"; shift ;;
        -h|--help)  usage 0 ;;
        -*)         echo "unknown option: $1" >&2; usage 2 ;;
        *)          USERS+=("$1") ;;
    esac
    shift
done
[ ${#USERS[@]} -gt 0 ] || USERS=(alice bob)

case "$PORT" in
    ''|*[!0-9]*) echo "port must be a number: $PORT" >&2; exit 2 ;;
esac
for user in "${USERS[@]}"; do
    case "$user" in
        *[!A-Za-z0-9._-]*) echo "invalid user name: $user (A-Z a-z 0-9 . _ -)" >&2; exit 2 ;;
    esac
done

BIN="$ROOT/build/$PRESET"
LOGS="$ROOT/build/run-logs"
cd "$ROOT"

# --- build -----------------------------------------------------------------
if [ "$SHOULD_BUILD" -eq 1 ]; then
    if [ ! -f "$BIN/CMakeCache.txt" ]; then
        echo "==> configuring ($PRESET)"
        cmake --preset "$PRESET" >/dev/null
    fi
    echo "==> building ($PRESET)"
    cmake --build --preset "$PRESET" --target clack clack_server
fi
for exe in clack clack_server; do
    [ -x "$BIN/$exe" ] || { echo "missing $BIN/$exe (run without --no-build)" >&2; exit 1; }
done
mkdir -p "$LOGS"

if [ "$USE_KEYCHAIN" -eq 1 ] && [ "$(uname -s)" = "Darwin" ] && [ -z "${CLACK_CODESIGN_IDENTITY:-}" ] &&
   ! security find-identity -v -p codesigning 2>/dev/null | grep -q '"Clack Dev Signing"'; then
    echo "tip: run tools/dev-codesign-setup.sh once to stop the keychain prompt after every rebuild."
fi

# --- process bookkeeping ---------------------------------------------------
PIDS=()
cleanup() {
    trap - EXIT INT TERM
    if [ ${#PIDS[@]} -gt 0 ]; then
        echo
        echo "==> stopping"
        kill "${PIDS[@]}" 2>/dev/null || true
        # An idle client only notices SIGTERM at its next UI event, so give
        # everything 3 s to exit cleanly, then force it. SQLite's WAL makes
        # a killed client safe for its cache.
        for _ in $(seq 1 30); do
            local alive=0
            for pid in "${PIDS[@]}"; do
                kill -0 "$pid" 2>/dev/null && alive=1
            done
            [ "$alive" -eq 0 ] && break
            sleep 0.1
        done
        kill -KILL "${PIDS[@]}" 2>/dev/null || true
        wait "${PIDS[@]}" 2>/dev/null || true
    fi
}
trap cleanup EXIT
trap 'exit 130' INT TERM

port_is_open() {
    nc -z 127.0.0.1 "$PORT" >/dev/null 2>&1
}

# --- hub -------------------------------------------------------------------
if port_is_open; then
    echo "port $PORT is already in use (another hub still running?)." >&2
    echo "stop it, or pick another port with --port <n>." >&2
    exit 1
fi

echo "==> starting hub on 127.0.0.1:$PORT  (log: build/run-logs/server.log)"
"$BIN/clack_server" --port "$PORT" --local >"$LOGS/server.log" 2>&1 &
SERVER_PID=$!
PIDS+=("$SERVER_PID")

for _ in $(seq 1 100); do
    port_is_open && break
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        echo "the hub exited during startup:" >&2
        tail -n 20 "$LOGS/server.log" >&2
        exit 1
    fi
    sleep 0.1
done
port_is_open || { echo "the hub did not start listening within 10 s" >&2; exit 1; }

# --- clients ---------------------------------------------------------------
# Without the keychain a client cannot read its previous cache and deletes
# it, so those runs get their own folder instead of the real <name>.db.
CLIENT_FLAGS=()
CACHE_DIR="$ROOT"
CACHE_LABEL=""
if [ "$USE_KEYCHAIN" -eq 0 ]; then
    CLIENT_FLAGS+=(--no-keychain)
    CACHE_DIR="$ROOT/build/run-nokeychain"
    CACHE_LABEL="build/run-nokeychain/"
    mkdir -p "$CACHE_DIR"
    echo "==> --no-keychain: no keychain popups; password asked each launch, new E2EE identity each run"
fi

CLIENT_PIDS=()
for user in "${USERS[@]}"; do
    echo "==> starting $user  (cache: $CACHE_LABEL$user.db, log: build/run-logs/$user.log)"
    "$BIN/clack" --name "$user" --server "127.0.0.1:$PORT" --db "$CACHE_DIR/$user.db" \
        ${CLIENT_FLAGS[@]+"${CLIENT_FLAGS[@]}"} >"$LOGS/$user.log" 2>&1 &
    CLIENT_PIDS+=($!)
    PIDS+=($!)
done

echo "==> running. Close all client windows or press Ctrl+C to stop."
echo "    first run: choose 'Create an account' in each window."

# Wait for every client to exit, then the trap stops the hub. (macOS ships
# bash 3.2, which has no `wait -n`, so we wait for each in turn.)
for pid in "${CLIENT_PIDS[@]}"; do
    wait "$pid" || true
done
if ! kill -0 "$SERVER_PID" 2>/dev/null; then
    echo "note: the hub had already exited; see build/run-logs/server.log" >&2
fi
