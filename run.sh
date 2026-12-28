#!/usr/bin/env bash
# Builds Clack, starts a local hub and opens one client per user (alice and
# bob by default). Closing every client window, or pressing Ctrl+C here,
# stops everything.
#
#   ./run.sh                      debug build (ASan + UBSan), alice and bob
#   ./run.sh carol dave erin      other users (any number)
#   ./run.sh --release            optimised build
#   ./run.sh --no-build --port 7300
#   ./run.sh --no-keychain        sandbox: no keychain popups (see below)
#   ./run.sh --no-keychain --fresh   the same, with the sandbox emptied first
#
# Each user keeps their local cache in <name>.db in the repository root, so
# history survives between runs. The hub keeps clack-server.db. Logs go to
# build/run-logs/.
#
# --no-keychain runs a sandbox: clients never touch the macOS keychain (no
# popups), so each launch starts with an empty local cache, gets new E2EE
# identities, and asks for the password. To keep those keys away from your
# real accounts, the sandbox has its own hub on port 7201 with data in
# build/sandbox/. Accounts persist there: create them on the first sandbox
# run, then sign in. Encrypted messages from earlier runs cannot be read
# (their keys are gone); --fresh empties the sandbox. Your normal hub and
# <name>.db files are never touched.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
PRESET="debug"
PORT=""
SHOULD_BUILD=1
USE_KEYCHAIN=1
IS_FRESH=0
USERS=()

usage() {
    sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'
    exit "${1:-0}"
}

while [ $# -gt 0 ]; do
    case "$1" in
        --release)  PRESET="release" ;;
        --debug)    PRESET="debug" ;;
        --no-build) SHOULD_BUILD=0 ;;
        --no-keychain) USE_KEYCHAIN=0 ;;
        --fresh)    IS_FRESH=1 ;;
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

# The sandbox gets its own port so it can run next to the normal hub.
if [ "$IS_FRESH" -eq 1 ] && [ "$USE_KEYCHAIN" -eq 1 ]; then
    echo "--fresh only applies to the sandbox (--no-keychain)" >&2; exit 2
fi
if [ -z "$PORT" ]; then
    if [ "$USE_KEYCHAIN" -eq 1 ]; then PORT=7200; else PORT=7201; fi
fi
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

# Sandbox mode: a separate hub, so the per-launch E2EE identities never
# replace the keys of your real accounts.
HUB_FLAGS=()
CACHE_DIR="$ROOT"
CACHE_LABEL=""
CLIENT_FLAGS=()
if [ "$USE_KEYCHAIN" -eq 0 ]; then
    SANDBOX="$ROOT/build/sandbox"
    if [ "$IS_FRESH" -eq 1 ]; then
        rm -rf "$SANDBOX"
    fi
    IS_NEW_SANDBOX=0
    [ -f "$SANDBOX/server.db" ] || IS_NEW_SANDBOX=1
    mkdir -p "$SANDBOX"
    HUB_FLAGS=(--db "$SANDBOX/server.db" --blob-dir "$SANDBOX/blobs" --seg-dir "$SANDBOX/segments")
    CACHE_DIR="$SANDBOX"
    CACHE_LABEL="build/sandbox/"
    CLIENT_FLAGS=(--no-keychain)
    if [ "$IS_NEW_SANDBOX" -eq 1 ]; then
        echo "==> sandbox (--no-keychain): new and empty. Choose 'Create an account' in each window."
        echo "    (every launch starts with an empty local cache and new E2EE keys)"
    else
        echo "==> sandbox (--no-keychain): sign in with the passwords you chose for the sandbox."
        echo "    (every launch starts with an empty local cache; forgot passwords? ./run.sh --no-keychain --fresh)"
    fi
fi

echo "==> starting hub on 127.0.0.1:$PORT  (log: build/run-logs/server.log)"
"$BIN/clack_server" --port "$PORT" --local --registration open ${HUB_FLAGS[@]+"${HUB_FLAGS[@]}"} \
    >"$LOGS/server.log" 2>&1 &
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
CLIENT_PIDS=()
for user in "${USERS[@]}"; do
    echo "==> starting $user  (cache: $CACHE_LABEL$user.db, log: build/run-logs/$user.log)"
    "$BIN/clack" --name "$user" --server "127.0.0.1:$PORT" --db "$CACHE_DIR/$user.db" \
        ${CLIENT_FLAGS[@]+"${CLIENT_FLAGS[@]}"} >"$LOGS/$user.log" 2>&1 &
    CLIENT_PIDS+=($!)
    PIDS+=($!)
done

echo "==> running. Close all client windows or press Ctrl+C to stop."

# Wait for every client to exit, then the trap stops the hub. (macOS ships
# bash 3.2, which has no `wait -n`, so we wait for each in turn.)
for pid in "${CLIENT_PIDS[@]}"; do
    wait "$pid" || true
done
if ! kill -0 "$SERVER_PID" 2>/dev/null; then
    echo "note: the hub had already exited; see build/run-logs/server.log" >&2
fi
