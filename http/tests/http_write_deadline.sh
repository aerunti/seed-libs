#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: http_write_deadline.sh /path/to/seedc}"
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

"$SEEDC" "$ROOT/http/tests/http_write_deadline_test.sd" \
  "$TMP/http_write_deadline" >/dev/null
chmod +x "$TMP/http_write_deadline"
port="$(python3 - <<'PY'
import socket
s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()
PY
)"
"$TMP/http_write_deadline" "$port" >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
python3 - "$port" <<'PY'
import socket, sys
import time

port = int(sys.argv[1])
for _ in range(200):
    try:
        client = socket.create_connection(("127.0.0.1", port), timeout=1)
        break
    except OSError:
        import time; time.sleep(.02)
else:
    raise RuntimeError("HTTP write-deadline server did not start")
client.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
# Do not read the response. The reduced receive window and server send buffer
# force the 1 MiB write to block until its total deadline expires.
client.settimeout(3)
client.sendall(b"GET /large HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
time.sleep(.8)
client.close()
PY
wait "$SERVER_PID"
SERVER_PID=""
[ "$(cat "$TMP/server.log")" = "ok" ]
echo "http-write-deadline: slow peer is bounded by one total write deadline"
