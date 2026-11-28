#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: http_route_server.sh /path/to/seedc}"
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

"$SEEDC" "$ROOT/http/tests/http_route_server_test.sd" \
  "$TMP/http_route_server" >/dev/null
chmod +x "$TMP/http_route_server"
port="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')"
"$TMP/http_route_server" "$port" >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
python3 - "$port" <<'PY'
import socket, struct, sys, time
port = int(sys.argv[1])
def request(method, path, expected_status, expected_body):
    for _ in range(100):
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2)
            break
        except ConnectionRefusedError:
            time.sleep(.02)
    else:
        raise RuntimeError("Seed HTTP route server did not start")
    sock.sendall((method + " " + path + " HTTP/1.1\r\nHost: localhost\r\n"
                  "Connection: close\r\n\r\n").encode())
    response = b""
    while True:
        part = sock.recv(4096)
        if not part:
            break
        response += part
    sock.close()
    head, body = response.split(b"\r\n\r\n", 1)
    status = int(head.split(b" ", 2)[1])
    if status != expected_status or body != expected_body:
        raise RuntimeError("unexpected response: %r" % response)
def receive_one(sock):
    data = b""
    while b"\r\n\r\n" not in data:
        try:
            part = sock.recv(4096)
        except ConnectionResetError as error:
            raise RuntimeError("connection reset during response headers: %r" % data) from error
        if not part:
            raise RuntimeError("connection closed before response headers")
        data += part
    head, rest = data.split(b"\r\n\r\n", 1)
    headers = {}
    for line in head.split(b"\r\n")[1:]:
        key, value = line.split(b":", 1)
        headers[key.strip().lower()] = value.strip().lower()
    length = int(headers[b"content-length"])
    while len(rest) < length:
        try:
            part = sock.recv(4096)
        except ConnectionResetError as error:
            raise RuntimeError("connection reset during response body: %r %r" % (head, rest)) from error
        if not part:
            break
        rest += part
    return head, rest[:length], headers[b"connection"]
# Leave the first worker blocked on a partial request while the second client
# completes. The second response must arrive before the first request resumes.
first_client = socket.create_connection(("127.0.0.1", port), timeout=2)
first_client.settimeout(3)
first_client.sendall(b"GET /first HTTP/1.1\r\nHost: ")
second_client = socket.create_connection(("127.0.0.1", port), timeout=2)
second_client.settimeout(3)
second_client.sendall(b"GET /second HTTP/1.1\r\nHost: localhost\r\n"
                      b"Connection: close\r\n\r\n")
head, body, connection = receive_one(second_client)
if not head.startswith(b"HTTP/1.1 200 ") or body != b"second" or connection != b"close":
    raise RuntimeError("second concurrent worker response is invalid: %r" % head)
second_client.close()
first_client.sendall(b"localhost\r\nConnection: close\r\n\r\n")
head, body, connection = receive_one(first_client)
if not head.startswith(b"HTTP/1.1 200 ") or body != b"first" or connection != b"close":
    raise RuntimeError("first concurrent worker response is invalid: %r" % head)
first_client.close()
for _ in range(100):
    try:
        persistent = socket.create_connection(("127.0.0.1", port), timeout=2)
        break
    except ConnectionRefusedError:
        time.sleep(.02)
else:
    raise RuntimeError("Seed HTTP route server did not start")
persistent.sendall(b"GET /health HTTP/1.0\r\nHost: localhost\r\n"
                   b"Connection: keep-alive\r\n\r\n")
head, body, connection = receive_one(persistent)
if (not head.startswith(b"HTTP/1.0 200 ") or body != b"ready" or
        connection != b"keep-alive"):
    raise RuntimeError("first persistent response is invalid: %r" % head)
persistent.sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
head, body, connection = receive_one(persistent)
if b" 200 " not in head or body != b"ready" or connection != b"close":
    raise RuntimeError("closing persistent response is invalid: %r" % head)
persistent.close()
slow = socket.create_connection(("127.0.0.1", port), timeout=2)
slow.settimeout(3)
slow.sendall(b"GET /health HTTP/1.1\r\n")
time.sleep(.2)
slow.sendall(b"Host: localhost\r\n")
time.sleep(.2)
slow.sendall(b"X-Slow: one\r\n")
response = b""
while True:
    part = slow.recv(4096)
    if not part:
        break
    response += part
slow.close()
if b"HTTP/1.1 408 Request Timeout" not in response:
    raise RuntimeError("slow HTTP headers did not hit their deadline: %r" % response)
slow_body = socket.create_connection(("127.0.0.1", port), timeout=2)
slow_body.settimeout(3)
slow_body.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                  b"Content-Length: 12\r\nConnection: close\r\n\r\n")
time.sleep(.25)
slow_body.sendall(b"ab")
time.sleep(.25)
slow_body.sendall(b"cd")
response = b""
while True:
    part = slow_body.recv(4096)
    if not part:
        break
    response += part
slow_body.close()
if b"HTTP/1.1 408 Request Timeout" not in response:
    raise RuntimeError("slow HTTP body did not hit its deadline: %r" % response)
bounded = socket.create_connection(("127.0.0.1", port), timeout=2)
bounded.settimeout(3)
bounded.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                b"Content-Length: 100\r\nConnection: close\r\n\r\n")
response = b""
while True:
    part = bounded.recv(4096)
    if not part:
        break
    response += part
bounded.close()
if b"HTTP/1.1 400 Bad Request" not in response or b"HTTP body exceeds limit" not in response:
    raise RuntimeError("configured HTTP body limit was not enforced: %r" % response)
idle = socket.create_connection(("127.0.0.1", port), timeout=2)
idle.settimeout(3)
idle.sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\n"
             b"Connection: keep-alive\r\n\r\n")
head, body, connection = receive_one(idle)
if b" 200 " not in head or body != b"ready" or connection != b"keep-alive":
    raise RuntimeError("idle HTTP test did not enter keep-alive: %r" % head)
head, body, connection = receive_one(idle)
if b" 408 Request Timeout" not in head:
    raise RuntimeError("idle HTTP keep-alive did not expire: %r" % head)
if idle.recv(1) != b"":
    raise RuntimeError("idle HTTP connection remained open after 408")
idle.close()
large_body = b"x" * 1048576
fragmented_body = socket.create_connection(("127.0.0.1", port), timeout=2)
fragmented_body.settimeout(4)
fragmented_body.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                        b"Content-Length: 1048576\r\nConnection: close\r\n\r\n" +
                        large_body[:8192])
time.sleep(.1)
fragmented_body.sendall(large_body[8192:])
head, body, connection = receive_one(fragmented_body)
if b" 405 " not in head or body != b"method not allowed" or connection != b"close":
    raise RuntimeError("fragmented 1 MiB HTTP request was not read completely: %r" % head)
fragmented_body.close()
# The pool is configured for two workers. Keep both slots occupied and verify
# the third connection waits until any worker completes. A peer disconnect
# during a request must not take down the pool.
dropped_pool = socket.create_connection(("127.0.0.1", port), timeout=2)
dropped_pool.sendall(b"GET /health HTTP/1.1\r\nHost: ")
# Let the server consume the partial headers and block in its next read before
# forcing ECONNRESET; this covers the recoverable socket-read path.
time.sleep(.1)
drop_linger = struct.pack("ii", 1, 0)
dropped_pool.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, drop_linger)
dropped_pool.close()
first_pool = socket.create_connection(("127.0.0.1", port), timeout=2)
first_pool.settimeout(3)
first_pool.sendall(b"GET /health HTTP/1.1\r\nHost: ")
second_pool = socket.create_connection(("127.0.0.1", port), timeout=2)
second_pool.settimeout(3)
second_pool.sendall(b"GET /health HTTP/1.1\r\nHost: ")
third_pool = socket.create_connection(("127.0.0.1", port), timeout=2)
third_pool.settimeout(.25)
try:
    third_pool.recv(1)
    raise RuntimeError("third connection bypassed the two-worker limit")
except socket.timeout:
    pass
first_pool.sendall(b"localhost\r\nContent-Length: 100\r\n"
                   b"Connection: close\r\n\r\n")
head, body, connection = receive_one(first_pool)
if b" 400 " not in head or body != b"HTTP body exceeds limit" or connection != b"close":
    raise RuntimeError("configured pool body limit was not enforced: %r" % head)
first_pool.close()
third_pool.settimeout(3)
third_pool.sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\n"
                   b"Connection: keep-alive\r\n\r\n")
head, body, connection = receive_one(third_pool)
if b" 200 " not in head or body != b"ready" or connection != b"keep-alive":
    raise RuntimeError("pool blocked on the slow newest worker: %r" % head)
third_pool.sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\n"
                   b"Connection: keep-alive\r\n\r\n")
head, body, connection = receive_one(third_pool)
if b" 200 " not in head or body != b"ready" or connection != b"close":
    raise RuntimeError("pool request limit was not enforced: %r" % head)
third_pool.close()
head, body, connection = receive_one(second_pool)
if b" 408 " not in head or connection != b"close":
    raise RuntimeError("pool request deadline was not enforced: %r" % head)
second_pool.close()
PY
wait "$SERVER_PID"
SERVER_PID=""
[ "$(cat "$TMP/server.log")" = "ok" ] || {
  cat "$TMP/server.log" >&2
  echo "HTTP route server did not complete cleanly" >&2
  exit 1
}
echo "http-route-server: bounded workers, fragmented bodies, deadlines and idle keep-alive ok"
