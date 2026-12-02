#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:-}"
[ -x "$SEEDC" ] || { echo "usage: net_hostname.sh /path/to/seedc" >&2; exit 2; }
TMP="$(mktemp -d)"
PORT=18731
SERVER_PID=""
cleanup() {
  if [ -n "$SERVER_PID" ]; then kill "$SERVER_PID" 2>/dev/null || true; fi
  rm -rf "$TMP"
}
trap cleanup EXIT

"$SEEDC" "$ROOT/net/tests/net_hostname_test.sd" "$TMP/net_hostname" >/dev/null
chmod +x "$TMP/net_hostname"

"$TMP/net_hostname" server "$PORT" >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 100); do
  grep -q '^ready$' "$TMP/server.log" 2>/dev/null && break
  kill -0 "$SERVER_PID" 2>/dev/null || { cat "$TMP/server.log" >&2; exit 1; }
  sleep 0.02
done
grep -q '^ready$' "$TMP/server.log" || { cat "$TMP/server.log" >&2; exit 1; }

CLIENT="$("$TMP/net_hostname" client "$PORT")"
[ "$CLIENT" = "ok" ] || { echo "net-hostname: client output: $CLIENT" >&2; exit 1; }
if ! wait "$SERVER_PID"; then cat "$TMP/server.log" >&2; exit 1; fi
SERVER_PID=""
grep -q '^ok$' "$TMP/server.log" || { cat "$TMP/server.log" >&2; exit 1; }

echo "net-hostname: ok"
