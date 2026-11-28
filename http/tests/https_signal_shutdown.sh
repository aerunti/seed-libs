#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: https_signal_shutdown.sh /path/to/seedc}"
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
openssl req -x509 -newkey rsa:2048 -nodes -keyout "$TMP/key.pem" \
  -out "$TMP/cert.pem" -days 2 -subj "/CN=localhost" \
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" >/dev/null 2>&1
"$SEEDC" "$ROOT/http/tests/https_signal_shutdown_test.sd" "$TMP/server" >/dev/null
chmod +x "$TMP/server"
port="$(python3 - <<'PY'
import socket
s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()
PY
)"
"$TMP/server" "$port" "$TMP/cert.pem" "$TMP/key.pem" >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
python3 - "$port" "$SERVER_PID" <<'PY'
import os, signal, socket, ssl, sys, time
port, pid = int(sys.argv[1]), int(sys.argv[2])
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
ctx.check_hostname = False
ctx.verify_mode = ssl.CERT_NONE
for _ in range(200):
    try:
        raw = socket.create_connection(("127.0.0.1", port), timeout=1)
        client = ctx.wrap_socket(raw, server_hostname="localhost")
        break
    except OSError:
        time.sleep(.02)
else:
    raise RuntimeError("signal HTTPS server did not start")
client.settimeout(5)
client.sendall(b"GET /health HTTP/1.1\r\nHost: ")
time.sleep(.1)
os.kill(pid, signal.SIGTERM)
time.sleep(.1)
client.sendall(b"localhost\r\nConnection: close\r\n\r\n")
response = b""
while True:
    part = client.recv(4096)
    if not part: break
    response += part
client.close()
if b"HTTP/1.1 200 OK" not in response or not response.endswith(b"ready"):
    raise RuntimeError("SIGTERM shutdown failed to drain TLS request: %r" % response)
PY
wait "$SERVER_PID"
SERVER_PID=""
[ "$(cat "$TMP/server.log")" = "ready
ok" ]
echo "ok HTTPS SIGTERM shutdown drains in-flight workers"
