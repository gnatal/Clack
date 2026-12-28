#!/usr/bin/env bash
# Try the Part 21 Admin Console by hand: a throwaway hub plus three clients
# (alice, bob, carol), each with its own data directory and --no-keychain
# (so every launch asks for passwords and starts with an empty local cache).
#
#   ./run-admin.sh                 fresh hub in /tmp/clack-try (+ Grafana/Prometheus if Docker is running)
#   ./run-admin.sh --legal-hold    same, with the legal-hold shield badge
#   ./run-admin.sh --keep          reuse the previous hub's data (clients still start with an empty local cache)
#   ./run-admin.sh --no-build      skip the rebuild of build/debug
#   ./run-admin.sh --no-monitoring skip starting Prometheus + Grafana containers
#
# Environment: CLACK_TRY_DIR (default /tmp/clack-try), CLACK_PORT (7200),
# CLACK_ADMIN_PORT (9200), CLACK_PROMETHEUS_PORT (9090), CLACK_GRAFANA_PORT (3000).
# Ctrl+C stops the hub, every client, and monitoring containers.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD="$ROOT/build/debug"
DIR="${CLACK_TRY_DIR:-/tmp/clack-try}"
PORT="${CLACK_PORT:-7200}"
ADMIN_PORT="${CLACK_ADMIN_PORT:-9200}"
PROM_PORT="${CLACK_PROMETHEUS_PORT:-9090}"
GRAFANA_PORT="${CLACK_GRAFANA_PORT:-3000}"
KEEP=0
SHOULD_BUILD=1
MONITORING=1
MONITORING_STARTED=0
HUB_EXTRA=()

for arg in "$@"; do
    case "$arg" in
        --keep)          KEEP=1 ;;
        --no-build)      SHOULD_BUILD=0 ;;
        --no-monitoring) MONITORING=0 ;;
        --legal-hold)    HUB_EXTRA+=(--legal-hold true) ;;
        -h|--help)       sed -n '2,14p' "$0"; exit 0 ;;
        *)               echo "unknown option: $arg" >&2; exit 2 ;;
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
IS_NEW_HUB=1
[[ -f "$DIR/hub.db" ]] && IS_NEW_HUB=0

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
    if [[ "$MONITORING_STARTED" -eq 1 ]]; then
        docker rm -f clack-try-grafana clack-try-prometheus >/dev/null 2>&1 || true
        docker network rm clack-try-mon >/dev/null 2>&1 || true
    fi
    echo "Hub data kept in $DIR (run with --keep to reuse the hub; clients use --no-keychain and start with an empty local cache)."
    exit 0
}
trap cleanup EXIT INT TERM

start_monitoring() {
    if [[ "$MONITORING" -eq 0 ]]; then
        return 0
    fi
    if ! command -v docker >/dev/null 2>&1 || ! docker info >/dev/null 2>&1; then
        echo "==> Docker not running; skipping Prometheus/Grafana (pass --no-monitoring to silence)"
        return 0
    fi
    local prom_cfg="$ROOT/build/run-logs/prometheus-try.yml"
    mkdir -p "$(dirname "$prom_cfg")"
    cat >"$prom_cfg" <<EOF
global:
  scrape_interval: 5s
  evaluation_interval: 5s

rule_files:
  - /etc/prometheus/alerts.yml

scrape_configs:
  - job_name: clack_server
    metrics_path: /metrics
    static_configs:
      - targets: ["host.docker.internal:${ADMIN_PORT}"]
        labels:
          service: clack_server
EOF
    docker rm -f clack-try-grafana clack-try-prometheus >/dev/null 2>&1 || true
    docker network create clack-try-mon >/dev/null 2>&1 || true
    echo "==> starting Prometheus (127.0.0.1:$PROM_PORT) and Grafana (127.0.0.1:$GRAFANA_PORT)"
    docker run -d --name clack-try-prometheus --network clack-try-mon --network-alias prometheus \
        --add-host=host.docker.internal:host-gateway \
        -p "127.0.0.1:${PROM_PORT}:9090" \
        -v "$prom_cfg:/etc/prometheus/prometheus.yml:ro" \
        -v "$ROOT/deploy/monitoring/alerts.yml:/etc/prometheus/alerts.yml:ro" \
        prom/prometheus:v3.2.1 >/dev/null
    docker run -d --name clack-try-grafana --network clack-try-mon \
        -p "127.0.0.1:${GRAFANA_PORT}:3000" \
        -e GF_SECURITY_ADMIN_USER=admin \
        -e GF_SECURITY_ADMIN_PASSWORD=clack \
        -e GF_USERS_ALLOW_SIGN_UP=false \
        -e GF_ANALYTICS_REPORTING_ENABLED=false \
        -e GF_DASHBOARDS_DEFAULT_HOME_DASHBOARD_PATH=/var/lib/grafana/dashboards/grafana-clack-dashboard.json \
        -v "$ROOT/deploy/monitoring/grafana/provisioning:/etc/grafana/provisioning:ro" \
        -v "$ROOT/deploy/monitoring/dashboards:/var/lib/grafana/dashboards:ro" \
        grafana/grafana-oss:11.5.2 >/dev/null
    MONITORING_STARTED=1
}

echo "==> hub on 127.0.0.1:$PORT (admin/SCIM on 127.0.0.1:$ADMIN_PORT), log: $DIR/hub.log"
(cd "$DIR" && exec "$BUILD/clack_server" --local --port "$PORT" --registration open \
    --db hub.db --blob-dir blobs --seg-dir segments --admin-bind 0.0.0.0 --admin-port "$ADMIN_PORT" \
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
start_monitoring

start_client() {
    local name="$1"
    "$BUILD/clack" --name "$name" --server "127.0.0.1:$PORT" \
        --data-dir "$DIR/$name" --no-keychain >"$DIR/$name.log" 2>&1 &
    PIDS+=($!)
    echo "    started $name (log: $DIR/$name.log)"
}

echo "==> clients run with --no-keychain: every launch starts with an empty local cache"
echo "    (and new per-launch E2EE keys), and asks for passwords again."
if [[ "$IS_NEW_HUB" -eq 1 ]]; then
    echo "==> alice (the first account becomes the Owner)"
    start_client alice
    echo
    echo "Create alice's account in her window first, then press Enter to start bob and carol."
    read -r _
    start_client bob
    start_client carol
else
    echo "==> reusing hub in $DIR (sign in with the passwords you chose earlier)"
    start_client alice
    start_client bob
    start_client carol
fi

cat <<EOF

Things to try (details: documentation/enterprise_self_hosting.md):
  * alice: sidebar footer -> Admin Console -> Users -> make bob an Admin
  * bob:   try to demote or deactivate alice (refused)
  * alice: create #announcements, Channels -> posting "Managers only"; carol can't post
  * carol: right-click a message -> Report message; alice sees it under Moderation
  * bob:   Users -> deactivate carol (she is signed out and can't sign in again)
  * alice: Audit tab; Storage -> Export workspace (ZIP in $DIR/hub.db-exports/)

Server checks (in another terminal):
  $BUILD/clack_server --status --admin-port $ADMIN_PORT
  $BUILD/clack_server --db $DIR/hub.db --verify-audit
  $BUILD/clack_server --verify-export $DIR/hub.db-exports/<file>.zip
  Metrics:    http://127.0.0.1:$ADMIN_PORT/metrics
  Prometheus: http://127.0.0.1:$PROM_PORT
  Grafana:    http://127.0.0.1:$GRAFANA_PORT  (admin / clack)

Press Ctrl+C to stop everything.
EOF

wait
