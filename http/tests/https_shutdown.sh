#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: https_shutdown.sh /path/to/seedc}"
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

openssl req -x509 -newkey rsa:2048 -nodes -keyout "$TMP/key.pem" \
  -out "$TMP/cert.pem" -days 2 -subj "/CN=localhost" \
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" >/dev/null 2>&1
"$SEEDC" "$ROOT/http/tests/https_shutdown_test.sd" "$TMP/https_shutdown" >/dev/null
chmod +x "$TMP/https_shutdown"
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
"$TMP/https_shutdown" "$port" "$shutdown_port" "$TMP/cert.pem" \
  "$TMP/key.pem" >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
python3 - "$port" "$shutdown_port" <<'PY'
import socket, ssl, sys, time
port, shutdown_port = map(int, sys.argv[1:])
context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
context.check_hostname = False
context.verify_mode = ssl.CERT_NONE
def connect(retry=False):
    for _ in range(150 if retry else 1):
        try:
            raw = socket.create_connection(("127.0.0.1", port), timeout=1)
            return context.wrap_socket(raw, server_hostname="localhost")
        except OSError:
            if not retry:
                raise
            time.sleep(.02)
    raise RuntimeError("controlled HTTPS server did not start")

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
            raise RuntimeError("shutdown HTTPS worker ignored configured body limit: %r" % response)
    elif b"HTTP/1.1 200 OK" not in response or not response.endswith(b"ready"):
        raise RuntimeError("reusable HTTPS worker failed a completed request: %r" % response)

client = connect(retry=True)
client.settimeout(4)
client.sendall(b"GET /health HTTP/1.1\r\nHost: ")
time.sleep(.15)
request_once(connect())
request_once(connect(), oversized=True)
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
    raise RuntimeError("HTTPS server failed to drain its in-flight request: %r" % response)
PY
wait "$SERVER_PID"
SERVER_PID=""
[ "$(cat "$TMP/server.log")" = "ok" ]
echo "ok controlled HTTPS shutdown drains in-flight workers"
