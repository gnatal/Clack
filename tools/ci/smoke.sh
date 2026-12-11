#!/usr/bin/env bash
# Part 17 smoke test, run by CI on every OS after the unit tests.
#
#   tools/ci/smoke.sh <build-dir>
#
# 1. The client parses its command line and refuses a smuggled option after
#    a clack:// link (no window is opened).
# 2. The server creates its database in an empty directory, mints an invite,
#    then serves /healthz on loopback until it is stopped.
set -euo pipefail

build_dir="$(cd "${1:?usage: smoke.sh <build-dir>}" && pwd)"
exe=""
case "$(uname -s)" in
    MINGW* | MSYS* | CYGWIN*) exe=".exe" ;;
esac
client="${build_dir}/clack${exe}"
server="${build_dir}/clack_server${exe}"

work="$(mktemp -d)"
server_pid=""
cleanup() {
    if [ -n "${server_pid}" ]; then
        kill "${server_pid}" 2>/dev/null || true
        wait "${server_pid}" 2>/dev/null || true
    fi
    rm -rf "${work}"
}
trap cleanup EXIT

echo "== client: --help"
"${client}" --help > /dev/null

echo "== client: --url-handler refuses extra arguments"
if "${client}" --url-handler "clack://x" --font /tmp/evil.ttf 2> /dev/null; then
    echo "FAIL: --url-handler accepted a smuggled option" >&2
    exit 1
fi

echo "== server: version and invite in an empty data directory"
cd "${work}"
"${server}" --version
"${server}" --create-invite | grep -q "clack://invite/"

echo "== server: /healthz over loopback"
port=$((17000 + RANDOM % 1000))
admin_port=$((port + 1000))
"${server}" --port "${port}" --admin-enabled true --admin-port "${admin_port}" > server.log 2>&1 &
server_pid=$!
for _ in $(seq 1 50); do
    if curl -fsS "http://127.0.0.1:${admin_port}/healthz" > health.json 2> /dev/null; then
        break
    fi
    sleep 0.2
done
cat health.json
grep -q '"status":"ok"' health.json
echo "smoke: ok"
