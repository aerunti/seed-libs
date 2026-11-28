#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: https_write_deadline.sh /path/to/seedc}"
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
"$SEEDC" "$ROOT/http/tests/https_write_deadline_test.sd" \
  "$TMP/https_write_deadline" >/dev/null
chmod +x "$TMP/https_write_deadline"
port="$(python3 - <<'PY'
import socket
s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()
PY
)"
"$TMP/https_write_deadline" "$port" "$TMP/cert.pem" "$TMP/key.pem" \
  >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
python3 - "$port" <<'PY'
import socket, ssl, sys, time
port = int(sys.argv[1])
context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
context.check_hostname = False
context.verify_mode = ssl.CERT_NONE
for _ in range(200):
    try:
        raw = socket.create_connection(("127.0.0.1", port), timeout=1)
        client = context.wrap_socket(raw, server_hostname="localhost")
        break
    except OSError:
        time.sleep(.02)
else:
    raise RuntimeError("HTTPS write-deadline server did not start")
client.sendall(b"GET /large HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
# Hold the TLS connection open without reading so the server send window closes.
time.sleep(.8)
client.close()
PY
wait "$SERVER_PID"
SERVER_PID=""
[ "$(cat "$TMP/server.log")" = "ok" ]
echo "https-write-deadline: slow TLS peer is bounded by one total write deadline"
