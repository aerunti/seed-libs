#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:-}"
[ -x "$SEEDC" ] || { echo "usage: http_stream.sh /path/to/seedc" >&2; exit 2; }
TMP="$(mktemp -d)"
SERVER_PID=""
cleanup() {
  if [ -n "$SERVER_PID" ]; then kill "$SERVER_PID" 2>/dev/null || true; fi
  if [ "${KEEP_HTTP_STREAM_TMP:-0}" = 1 ]; then
    echo "http-stream: preserved $TMP"
  else
    rm -rf "$TMP"
  fi
}
trap cleanup EXIT

"$SEEDC" "$ROOT/http/tests/http_stream_test.sd" "$TMP/http_stream" >/dev/null
chmod +x "$TMP/http_stream"

start_server() {
  local port="$1" limit="$2" log="$3"
  "$TMP/http_stream" server "$port" "$limit" >"$log" 2>&1 &
  SERVER_PID=$!
  for _ in $(seq 1 100); do
    grep -q '^ready$' "$log" 2>/dev/null && return 0
    kill -0 "$SERVER_PID" 2>/dev/null || { cat "$log" >&2; exit 1; }
    sleep 0.02
  done
  echo "http-stream: server did not start" >&2
  cat "$log" >&2
  exit 1
}

# A chunked response above 10 MiB, authenticated, read through the streaming
# client with a 32 MiB response limit.
start_server 18710 16777216 "$TMP/server1.log"
output="$("$TMP/http_stream" client 18710 33554432)"
[ "$output" = "ok" ] || { echo "http-stream: large response failed: $output" >&2; exit 1; }
if ! wait "$SERVER_PID"; then cat "$TMP/server1.log" >&2; exit 1; fi
SERVER_PID=""
grep -q '^ok$' "$TMP/server1.log" || { cat "$TMP/server1.log" >&2; exit 1; }

# Per-route limit: the writer refuses to send more than the configured limit.
start_server 18711 1048576 "$TMP/server2.log"
timeout 5 "$TMP/http_stream" client 18711 33554432 >/dev/null 2>&1 || true
if wait "$SERVER_PID"; then
  echo "http-stream: route body limit was not enforced" >&2
  cat "$TMP/server2.log" >&2
  exit 1
fi
SERVER_PID=""
grep -q 'HTTP stream body exceeds route limit' "$TMP/server2.log" || {
  cat "$TMP/server2.log" >&2
  exit 1
}

# Client cap: the same 10 MiB stream is rejected when the reader limit is 1 MiB.
start_server 18712 16777216 "$TMP/server3.log"
output="$("$TMP/http_stream" client 18712 1048576)"
[ "$output" = "ok" ] || { echo "http-stream: client cap failed: $output" >&2; exit 1; }
kill "$SERVER_PID" 2>/dev/null || true
wait "$SERVER_PID" 2>/dev/null || true
SERVER_PID=""

echo "http-stream: ok"
