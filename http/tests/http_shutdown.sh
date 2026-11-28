#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: http_shutdown.sh /path/to/seedc}"
TMP="$(mktemp -d)"
SERVER_PID=""
cleanup() {
  local rc=$?
  if [ -n "$SERVER_PID" ]; then
    kill "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  if [ "$rc" -ne 0 ] && [ -f "$TMP/server.log" ]; then
    cat "$TMP/server.log" >&2
  fi
  rm -rf "$TMP"
  return "$rc"
}
trap cleanup EXIT

"$SEEDC" "$ROOT/http/tests/http_shutdown_test.sd" "$TMP/http_shutdown" >/dev/null
chmod +x "$TMP/http_shutdown"
read -r port shutdown_port < <(python3 - <<'PY'
import socket
socks = []
for _ in range(2):
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    socks.append(sock)
print(*(sock.getsockname()[1] for sock in socks))
for sock in socks:
    sock.close()
PY
)
"$TMP/http_shutdown" "$port" "$shutdown_port" >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
python3 - "$port" "$shutdown_port" <<'PY'
import socket, sys, time
port, shutdown_port = map(int, sys.argv[1:])
def connect():
    for _ in range(150):
        try:
            return socket.create_connection(("127.0.0.1", port), timeout=1)
        except OSError:
            time.sleep(.02)
    raise RuntimeError("controlled HTTP server did not start")

def request_once(client, oversized=False):
    client.settimeout(4)
    if oversized:
        client.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\nContent-Length: 8\r\nConnection: close\r\n\r\n")
    else:
        client.sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
    response = b""
    while True:
        part = client.recv(4096)
        if not part:
            break
        response += part
    client.close()
    if oversized:
        if b"HTTP/1.1 400 Bad Request" not in response or b"HTTP body exceeds limit" not in response:
            raise RuntimeError("shutdown HTTP worker ignored configured body limit: %r" % response)
    elif b"HTTP/1.1 200 OK" not in response or not response.endswith(b"ready"):
        raise RuntimeError("reusable HTTP worker failed a completed request: %r" % response)

client = connect()
client.settimeout(4)
client.sendall(b"GET /health HTTP/1.1\r\nHost: ")
time.sleep(.15)
request_once(socket.create_connection(("127.0.0.1", port), timeout=2))
request_once(socket.create_connection(("127.0.0.1", port), timeout=2), oversized=True)
with socket.create_connection(("127.0.0.1", shutdown_port), timeout=2):
    pass
time.sleep(.15)
client.sendall(b"localhost\r\nConnection: close\r\n\r\n")
response = b""
while True:
    part = client.recv(4096)
    if not part:
        break
    response += part
client.close()
if b"HTTP/1.1 200 OK" not in response or not response.endswith(b"ready"):
    raise RuntimeError("server failed to drain its in-flight request: %r" % response)
PY
wait "$SERVER_PID"
SERVER_PID=""
[ "$(cat "$TMP/server.log")" = "ok" ]
echo "ok controlled HTTP shutdown drains in-flight workers"
