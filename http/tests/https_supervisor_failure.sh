#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: https_supervisor_failure.sh /path/to/seedc}"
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
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 \
  -out "$TMP/mismatched-key.pem" >/dev/null 2>&1
"$SEEDC" "$ROOT/http/tests/https_supervisor_failure_test.sd" \
  "$TMP/https_supervisor_failure" >/dev/null
chmod +x "$TMP/https_supervisor_failure"

peer_port="$(python3 - <<'PY'
import socket
sock = socket.socket()
sock.bind(("127.0.0.1", 0))
print(sock.getsockname()[1])
sock.close()
PY
 )"
python3 - "$TMP/https_supervisor_failure" "$peer_port" \
  "$TMP/cert.pem" "$TMP/key.pem" <<'PY'
import socket, subprocess, sys
program, peer_port, cert, key = sys.argv[1:]
peer = socket.socket()
peer.bind(("127.0.0.1", int(peer_port)))
peer.listen(1)
peer.settimeout(5)
server = subprocess.Popen([program, "accept", peer_port, cert, key],
                          stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True)
try:
    try:
        connection, _ = peer.accept()
    except TimeoutError:
        out, err = server.communicate(timeout=2)
        raise RuntimeError("HTTPS accept probe was not connected: %r %r "
                           "(status %d)" % (out, err, server.returncode))
    connection.sendall(b"wake accept on a connected, non-listening socket")
    connection.close()
    out, err = server.communicate(timeout=5)
    if server.returncode != 0 or out.strip() != "ok":
        raise RuntimeError("HTTPS accept failure was not reported cleanly: "
                           "%r %r" % (out, err))
finally:
    peer.close()
    if server.poll() is None:
        server.kill()
        server.wait()
print("https-supervisor: invalid listener accept error is isolated")
PY

python3 - "$TMP/https_supervisor_failure" "$TMP/cert.pem" \
  "$TMP/key.pem" <<'PY'
import resource, subprocess, sys
program, cert, key = sys.argv[1:]
def limit_fds():
    resource.setrlimit(resource.RLIMIT_NOFILE, (6, 6))
result = subprocess.run([program, "duplicate", "0", cert, key],
                        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                        text=True, timeout=8, preexec_fn=limit_fds)
if result.returncode != 0 or result.stdout.strip() != "ok":
    raise RuntimeError("HTTPS listener duplication failure was not cleaned "
                       "up: %r %r (status %d)" %
                       (result.stdout, result.stderr, result.returncode))
print("https-supervisor: EMFILE during listener duplication is cleaned up")
PY

python3 - "$TMP/https_supervisor_failure" "$TMP/cert.pem" \
  "$TMP/mismatched-key.pem" <<'PY'
import subprocess, sys
program, cert, mismatched_key = sys.argv[1:]
result = subprocess.run([program, "credentials", cert, mismatched_key],
                        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                        text=True, timeout=8)
if result.returncode != 0 or result.stdout.strip() != "ok":
    raise RuntimeError("HTTPS pool did not reject bad credentials before "
                       "accepting clients: %r %r (status %d)" %
                       (result.stdout, result.stderr, result.returncode))
print("https-supervisor: mismatched credentials fail before accept")
PY
