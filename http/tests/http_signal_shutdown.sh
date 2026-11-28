#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: http_signal_shutdown.sh /path/to/seedc}"
SIGNAL_NAME="${2:-SIGTERM}"
case "$SIGNAL_NAME" in SIGINT|SIGTERM) ;; *) echo "unsupported signal: $SIGNAL_NAME" >&2; exit 2 ;; esac
TMP="$(mktemp -d)"
SERVER_PID=""
cleanup() {
  local rc=$?
  if [ -n "$SERVER_PID" ]; then
    kill "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  if [ "$rc" -ne 0 ] && [ -f "$TMP/server.log" ]; then cat "$TMP/server.log" >&2; fi
  rm -rf "$TMP"
  return "$rc"
}
trap cleanup EXIT

"$SEEDC" "$ROOT/http/tests/http_signal_shutdown_test.sd" "$TMP/server" >/dev/null
chmod +x "$TMP/server"
port="$(python3 - <<'PY'
import socket
s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()
PY
)"
"$TMP/server" "$port" >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
python3 - "$port" "$SERVER_PID" "$SIGNAL_NAME" <<'PY'
import os, signal, socket, sys, time
port, pid, signal_name = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
for _ in range(200):
    try:
        client = socket.create_connection(("127.0.0.1", port), timeout=1)
        break
    except OSError:
        time.sleep(.02)
else:
    raise RuntimeError("signal HTTP server did not start")
client.settimeout(5)
client.sendall(b"GET /health HTTP/1.1\r\nHost: ")
time.sleep(.1)
os.kill(pid, getattr(signal, signal_name))
time.sleep(.1)
client.sendall(b"localhost\r\nConnection: close\r\n\r\n")
response = b""
while True:
    part = client.recv(4096)
    if not part: break
    response += part
client.close()
if b"HTTP/1.1 200 OK" not in response or not response.endswith(b"ready"):
    raise RuntimeError("SIGTERM shutdown failed to drain request: %r" % response)
PY
wait "$SERVER_PID"
SERVER_PID=""
[ "$(cat "$TMP/server.log")" = "ready
ok" ]
echo "ok HTTP $SIGNAL_NAME shutdown drains in-flight workers"
