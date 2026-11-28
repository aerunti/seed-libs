#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: http_accept_failure.sh /path/to/seedc}"
TMP="$(mktemp -d)"
SERVER_PID=""
cleanup() {
  local rc=$?
  if [ -n "$SERVER_PID" ]; then
    kill "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  rm -rf "$TMP"
  return "$rc"
}
trap cleanup EXIT

"$SEEDC" "$ROOT/http/tests/http_accept_failure_test.sd" \
  "$TMP/http_accept_failure" >/dev/null
chmod +x "$TMP/http_accept_failure"
python3 - "$TMP/http_accept_failure" <<'PY'
import socket, subprocess, sys

program = sys.argv[1]
peer = socket.socket()
peer.bind(("127.0.0.1", 0))
peer.listen(1)
peer.settimeout(5)
peer_port = peer.getsockname()[1]
probe = socket.socket()
probe.bind(("127.0.0.1", 0))
shutdown_port = probe.getsockname()[1]
probe.close()
server = subprocess.Popen([program, str(peer_port), str(shutdown_port)],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True)
try:
    connection, _ = peer.accept()
    connection.sendall(b"wake accept on a connected, non-listening socket")
    connection.close()
    out, err = server.communicate(timeout=5)
    if server.returncode != 0 or out.strip() != "ok":
        raise RuntimeError("accept failure was not reported cleanly: %r %r" %
                           (out, err))
finally:
    peer.close()
    if server.poll() is None:
        server.kill()
        server.wait()
print("http-accept-failure: invalid listener is reported without hanging")
PY
