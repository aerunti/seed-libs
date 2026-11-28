#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: http_static_security.sh /path/to/seedc}"
command -v python3 >/dev/null || { echo "http-static: python3 required" >&2; exit 2; }
TMP="$(mktemp -d)"
SERVER_PID=""
cleanup() {
  if [ -n "$SERVER_PID" ]; then kill "$SERVER_PID" 2>/dev/null || true; wait "$SERVER_PID" 2>/dev/null || true; fi
  rm -rf "$TMP"
}
trap cleanup EXIT

mkdir -p "$TMP/root/sub" "$TMP/outside"
mkfifo "$TMP/root/fifo"
printf 'safe body\n' > "$TMP/root/sub/public.txt"
printf 'double-dot name\n' > "$TMP/root/sub/version..txt"
printf 'secret body\n' > "$TMP/outside/secret.txt"
ln -s "$TMP/outside/secret.txt" "$TMP/root/sub/escape.txt"
dd if=/dev/zero of="$TMP/root/large.txt" bs=1048577 count=1 status=none

"$SEEDC" "$ROOT/http/tests/http_static_server_test.sd" \
  "$TMP/static-server" >/dev/null
chmod +x "$TMP/static-server"
port="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')"
"$TMP/static-server" "$port" "$TMP/root" >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
python3 - "$port" <<'PY'
import socket, sys, time
port = int(sys.argv[1])
def get(path):
    for _ in range(50):
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=2)
            break
        except ConnectionRefusedError:
            time.sleep(.02)
    else:
        raise RuntimeError("Seed static server did not start")
    s.sendall(("GET " + path + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n").encode())
    response = b""
    while True:
        chunk = s.recv(4096)
        if not chunk:
            break
        response += chunk
    s.close()
    return response

blocked = get("/sub/escape.txt")
if b"HTTP/1.1 404 Not Found" not in blocked or b"secret body" in blocked:
    raise RuntimeError("symlink escape was not denied: %r" % blocked)
safe = get("/sub/public.txt")
if b"HTTP/1.1 200 OK" not in safe or not safe.endswith(b"safe body\n"):
    raise RuntimeError("safe static file failed: %r" % safe)
double_dot = get("/sub/version..txt")
if b"HTTP/1.1 200 OK" not in double_dot or not double_dot.endswith(b"double-dot name\n"):
    raise RuntimeError("valid dotted filename was rejected: %r" % double_dot)
large = get("/large.txt")
special = get("/fifo")
if b"HTTP/1.1 404 Not Found" not in special:
    raise RuntimeError("non-regular file was not rejected: %r" % special)
if b"HTTP/1.1 413 Payload Too Large" not in large:
    raise RuntimeError("oversized static file was not bounded: %r" % large)
PY
wait "$SERVER_PID"
SERVER_PID=""
[ "$(cat "$TMP/server.log")" = "ok" ] || { cat "$TMP/server.log" >&2; exit 1; }
echo "http-static: root confinement and 1 MiB limit ok"
