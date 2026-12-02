#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:-}"
[ -x "$SEEDC" ] || { echo "usage: http_tls.sh /path/to/seedc" >&2; exit 2; }
command -v openssl >/dev/null || { echo "http-tls: openssl CLI required" >&2; exit 2; }
command -v python3 >/dev/null || { echo "http-tls: python3 required" >&2; exit 2; }
TMP="$(mktemp -d)"
SERVER_PID=""
SEED_SERVER_PID=""
GEN_SERVER_PID=""
cleanup() {
  if [ -n "$SERVER_PID" ]; then kill "$SERVER_PID" 2>/dev/null || true; fi
  if [ -n "$SEED_SERVER_PID" ]; then kill "$SEED_SERVER_PID" 2>/dev/null || true; fi
  if [ -n "$GEN_SERVER_PID" ]; then kill "$GEN_SERVER_PID" 2>/dev/null || true; fi
  if [ "${KEEP_HTTP_TLS_TMP:-0}" = 1 ]; then
    echo "http-tls: preserved $TMP"
  else
    rm -rf "$TMP"
  fi
}
trap cleanup EXIT

openssl req -x509 -newkey rsa:2048 -nodes -keyout "$TMP/ca.key" \
  -out "$TMP/ca.pem" -days 2 -subj "/CN=Seed HTTPS test CA" \
  -addext "basicConstraints=critical,CA:TRUE" \
  -addext "keyUsage=critical,keyCertSign,cRLSign" >/dev/null 2>&1
openssl req -newkey rsa:2048 -nodes -keyout "$TMP/server.key" \
  -out "$TMP/server.csr" -subj "/CN=localhost" >/dev/null 2>&1
cat >"$TMP/server.ext" <<'EOF'
subjectAltName=DNS:localhost,IP:127.0.0.1,IP:0:0:0:0:0:0:0:1
extendedKeyUsage=serverAuth
keyUsage=digitalSignature,keyEncipherment
EOF
openssl x509 -req -in "$TMP/server.csr" -CA "$TMP/ca.pem" \
  -CAkey "$TMP/ca.key" -CAcreateserial -out "$TMP/server.pem" \
  -days 2 -extfile "$TMP/server.ext" >/dev/null 2>&1
mkdir -p "$TMP/newcerts"
touch "$TMP/index.txt"
printf '01\n' > "$TMP/expired-serial"
cat >"$TMP/expired-ca.cnf" <<EOF
[ ca ]
default_ca = CA_default
[ CA_default ]
database = $TMP/index.txt
new_certs_dir = $TMP/newcerts
certificate = $TMP/ca.pem
private_key = $TMP/ca.key
serial = $TMP/expired-serial
default_md = sha256
policy = policy_any
x509_extensions = server_ext
[ policy_any ]
commonName = supplied
[ server_ext ]
subjectAltName = DNS:localhost,IP:127.0.0.1
extendedKeyUsage = serverAuth
keyUsage = digitalSignature,keyEncipherment
EOF
openssl ca -batch -notext -config "$TMP/expired-ca.cnf" \
  -in "$TMP/server.csr" -out "$TMP/expired.pem" \
  -startdate 20200101000000Z -enddate 20200102000000Z >/dev/null 2>&1
openssl req -x509 -newkey rsa:2048 -nodes -keyout "$TMP/other.key" \
  -out "$TMP/other-ca.pem" -days 2 -subj "/CN=Other test CA" \
  -addext "basicConstraints=critical,CA:TRUE" \
  -addext "keyUsage=critical,keyCertSign,cRLSign" >/dev/null 2>&1

python3 - "$TMP" <<'PY' >"$TMP/server.log" 2>&1 &
import http.server, pathlib, socket, ssl, sys, threading
root = pathlib.Path(sys.argv[1])
class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/host-header" and self.headers.get("Host") != self.server.expected_host:
            status, body, location = 400, b"bad host", ""
        elif self.path == "/close-delimited":
            status, body, location = 200, b"close-delimited", ""
        elif self.path == "/abrupt-close":
            status, body, location = 200, b"truncated", ""
        elif self.path == "/redirect":
            status, body, location = 302, b"", "/ok"
        elif self.path == "/loop":
            status, body, location = 302, b"", "/loop"
        elif self.path == "/cross":
            status, body, location = 302, b"", "https://example.invalid/"
        else:
            status, body, location = 200, b"ok", ""
        self.send_response(status)
        if location:
            self.send_header("Location", location)
        if self.path not in ("/close-delimited", "/abrupt-close"):
            self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)
        if self.path == "/abrupt-close":
            self.connection.close()
    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length)
        authorized = (self.path == "/echo" and
                      self.headers.get("Authorization") == "Bearer seed-test")
        if authorized and self.headers.get("Idempotency-Key"):
            status, payload = 200, b'{"authorized":true,"idempotent":true}'
        elif self.path != "/echo":
            status, payload = 404, b'{"authorized":false,"error":"not found"}'
        else:
            status, payload = 401, b'{"authorized":false}'
        self.send_response(status)
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(payload)
    def log_message(self, *args):
        pass
class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True
    def get_request(self):
        while True:
            sock, address = super().get_request()
            try:
                return self.tls_context.wrap_socket(sock, server_side=True), address
            except ssl.SSLError:
                sock.close()
    def shutdown_request(self, request):
        try:
            request.unwrap().close()
        except (ssl.SSLError, OSError):
            request.close()
class Server6(Server):
    address_family = socket.AF_INET6
context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(root / "server.pem", root / "server.key")
server = Server(("127.0.0.1", 0), Handler)
server.tls_context = context
(root / "port").write_text(str(server.server_address[1]))
expired_context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
expired_context.load_cert_chain(root / "expired.pem", root / "server.key")
expired_server = Server(("127.0.0.1", 0), Handler)
expired_server.tls_context = expired_context
(root / "expired-port").write_text(str(expired_server.server_address[1]))
threading.Thread(target=expired_server.serve_forever, daemon=True).start()
probe = socket.socket()
probe.bind(("127.0.0.1", 0))
(root / "seed-port").write_text(str(probe.getsockname()[1]))
probe.close()
try:
    server6 = Server6(("::1", 0), Handler)
    server6.tls_context = context
    server6.expected_host = "[::1]:%d" % server6.server_address[1]
    (root / "port6").write_text(str(server6.server_address[1]))
    threading.Thread(target=server6.serve_forever, daemon=True).start()
except OSError:
    (root / "port6").write_text("0")
server.serve_forever()
PY
SERVER_PID=$!
for _ in $(seq 1 250); do
  [ -s "$TMP/port" ] && [ -s "$TMP/expired-port" ] && break
  kill -0 "$SERVER_PID" 2>/dev/null || { cat "$TMP/server.log" >&2; exit 1; }
  sleep 0.02
done
[ -s "$TMP/port" ] || { echo "http-tls: server did not start" >&2; exit 1; }
[ -s "$TMP/expired-port" ] || { echo "http-tls: expired-certificate server did not start" >&2; exit 1; }

"$SEEDC" "$ROOT/http/tests/http_tls_test.sd" "$TMP/http_tls_test" >/dev/null
chmod +x "$TMP/http_tls_test"
output="$(cd "$TMP" && ./http_tls_test \
  "$(cat "$TMP/port"),$(cat "$TMP/port6"),$(cat "$TMP/expired-port")" \
  "$TMP/ca.pem" "$TMP/other-ca.pem")"
[ "$output" = "ok" ] || { echo "http-tls: unexpected output: $output" >&2; exit 1; }

"$SEEDC" "$ROOT/http/tests/https_generic_test.sd" "$TMP/https_generic" >/dev/null
chmod +x "$TMP/https_generic"
output="$("$TMP/https_generic" "$(cat "$TMP/port")" \
  "$TMP/ca.pem" "$TMP/other-ca.pem")"
[ "$output" = "ok" ] || {
  echo "http-tls: generic HTTPS client failed: $output" >&2
  exit 1
}

"$SEEDC" "$ROOT/http/tests/http_tls_server_test.sd" \
  "$TMP/http_tls_server" >/dev/null
chmod +x "$TMP/http_tls_server"
"$TMP/http_tls_server" "$(cat "$TMP/seed-port")" \
  "$TMP/server.pem" "$TMP/server.key" "$TMP/other.key" \
  >"$TMP/seed-server.log" 2>&1 &
SEED_SERVER_PID=$!
python3 - "$TMP" <<'PY'
import http.client, pathlib, socket, ssl, struct, sys, threading, time
root = pathlib.Path(sys.argv[1])
port = int((root / "seed-port").read_text())
context = ssl.create_default_context(cafile=str(root / "ca.pem"))
def receive_one(sock):
    data = b""
    while b"\r\n\r\n" not in data:
        part = sock.recv(4096)
        if not part:
            raise RuntimeError("connection closed before response headers")
        data += part
    head, body = data.split(b"\r\n\r\n", 1)
    headers = {}
    for line in head.split(b"\r\n")[1:]:
        key, value = line.split(b":", 1)
        headers[key.strip().lower()] = value.strip().lower()
    length = int(headers[b"content-length"])
    while len(body) < length:
        part = sock.recv(4096)
        if not part:
            raise RuntimeError("connection closed before response body")
        body += part
    return head, body[:length], headers[b"connection"]
probe = socket.create_connection(("127.0.0.1", port), timeout=3)
probe.sendall(b"\x16\x03\x03\x00\x80\x01\x00\x00\x7c\x03\x03")
time.sleep(0.1)
probe.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
probe.close()
probe = socket.create_connection(("127.0.0.1", port), timeout=3)
probe.sendall(b"not a TLS ClientHello\r\n")
probe.close()
try:
    raw = socket.create_connection(("127.0.0.1", port), timeout=3)
    context.wrap_socket(raw, server_hostname="localhost")
    raise RuntimeError("HTTPS server accepted a mismatched private key")
except (ssl.SSLError, OSError, TimeoutError):
    pass
for attempt in range(50):
    try:
        connection = http.client.HTTPSConnection("localhost", port,
                                                  context=context, timeout=3)
        for version, version_text, mode in (
                (10, "HTTP/1.0", "keep-alive"),
                (11, "HTTP/1.1", "keep-alive"),
                (10, "HTTP/1.0", "close")):
            connection._http_vsn = version
            connection._http_vsn_str = version_text
            connection.request("GET", "/health",
                               headers={"Connection": mode})
            response = connection.getresponse()
            body = response.read()
            if response.status != 200 or body != b"ready":
                raise RuntimeError("unexpected HTTPS response: %r %r" %
                                   (response.status, body))
            if response.version != version:
                raise RuntimeError("HTTPS server did not preserve " + version_text)
        connection.close()
        break
    except ConnectionRefusedError:
        time.sleep(0.05)
else:
    raise RuntimeError("Seed HTTPS server did not accept a connection")
raw = socket.create_connection(("127.0.0.1", port), timeout=3)
connection = context.wrap_socket(raw, server_hostname="localhost")
connection.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                   b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
                   b"Z\r\n")
response = b""
while True:
    chunk = connection.recv(4096)
    if not chunk:
        break
    response += chunk
connection.close()
if b"HTTP/1.1 400 Bad Request" not in response:
    raise RuntimeError("malformed HTTPS chunk was not rejected: %r" % response)
raw = socket.create_connection(("127.0.0.1", port), timeout=3)
connection = context.wrap_socket(raw, server_hostname="localhost")
connection.sendall(b"GET /health HTTP/1.1\r\n")
time.sleep(0.2)
connection.sendall(b"Host: localhost\r\n")
time.sleep(0.2)
connection.sendall(b"X-Slow: one\r\n")
response = b""
while True:
    chunk = connection.recv(4096)
    if not chunk:
        break
    response += chunk
connection.close()
if b"HTTP/1.1 408 Request Timeout" not in response:
    raise RuntimeError("slow HTTPS header did not hit its deadline: %r" % response)
raw = socket.create_connection(("127.0.0.1", port), timeout=3)
connection = context.wrap_socket(raw, server_hostname="localhost")
connection.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                   b"Content-Length: 65536\r\nConnection: close\r\n\r\n")
time.sleep(0.25)
connection.sendall(b"ab")
time.sleep(0.25)
connection.sendall(b"cd")
response = b""
while True:
    chunk = connection.recv(4096)
    if not chunk:
        break
    response += chunk
connection.close()
if b"HTTP/1.1 408 Request Timeout" not in response:
    raise RuntimeError("slow HTTPS body did not hit its deadline: %r" % response)
raw = socket.create_connection(("127.0.0.1", port), timeout=3)
connection = context.wrap_socket(raw, server_hostname="localhost")
connection.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                   b"Content-Length: 100\r\nConnection: close\r\n\r\n")
response = b""
while True:
    chunk = connection.recv(4096)
    if not chunk:
        break
    response += chunk
connection.close()
if b"HTTP/1.1 400 Bad Request" not in response or b"HTTP body exceeds limit" not in response:
    raise RuntimeError("configured HTTPS body limit was not enforced: %r" % response)
raw = socket.create_connection(("127.0.0.1", port), timeout=3)
connection = context.wrap_socket(raw, server_hostname="localhost")
large_body = b"x" * 1048576
connection.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                   b"Content-Length: 1048576\r\nConnection: close\r\n\r\n" +
                   large_body[:8192])
time.sleep(0.05)
connection.sendall(large_body[8192:])
response = b""
while True:
    chunk = connection.recv(4096)
    if not chunk:
        break
    response += chunk
connection.close()
if b"HTTP/1.1 405 Method Not Allowed" not in response:
    raise RuntimeError("fragmented 1 MiB HTTPS body was not read completely: %r" % response)
raw = socket.create_connection(("127.0.0.1", port), timeout=3)
connection = context.wrap_socket(raw, server_hostname="localhost")
connection.sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\n"
                   b"Connection: keep-alive\r\n\r\n")
head, body, mode = receive_one(connection)
if b"HTTP/1.1 200 OK" not in head or body != b"ready" or mode != b"keep-alive":
    raise RuntimeError("idle HTTPS test did not enter keep-alive: %r" % head)
head, body, mode = receive_one(connection)
connection.close()
if b"HTTP/1.1 408 Request Timeout" not in head:
    raise RuntimeError("idle HTTPS keep-alive did not expire: %r" % head)
# A plaintext peer reaches the TLS listener first and fails its handshake. It
# must be isolated so the later verified clients still use the same pool.
bad_tls = socket.create_connection(("127.0.0.1", port), timeout=3)
bad_tls.sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\n\r\n")
bad_tls.close()
# Complete TLS, send partial headers, then reset. The server must observe a
# read failure and keep accepting later clients.
reset_raw = socket.create_connection(("127.0.0.1", port), timeout=3)
reset_tls = context.wrap_socket(reset_raw, server_hostname="localhost")
reset_tls.sendall(b"GET /health HTTP/1.1\r\nHost:")
reset_tls.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
reset_tls.close()
time.sleep(0.1)
stalled = []
for _ in range(2):
    raw = socket.create_connection(("127.0.0.1", port), timeout=3)
    connection = context.wrap_socket(raw, server_hostname="localhost")
    connection.sendall(b"GET /health HTTP/1.1\r\nHost: ")
    stalled.append(connection)
time.sleep(0.2)
third = {}
def connect_third():
    raw = socket.create_connection(("127.0.0.1", port), timeout=4)
    third["socket"] = context.wrap_socket(raw, server_hostname="localhost")
thread = threading.Thread(target=connect_third)
thread.start()
time.sleep(0.25)
if "socket" in third:
    raise RuntimeError("HTTPS pool accepted beyond its worker limit")
stalled[0].sendall(b"localhost\r\nConnection: close\r\n\r\n")
response = b""
while True:
    chunk = stalled[0].recv(4096)
    if not chunk:
        break
    response += chunk
stalled[0].close()
if b"HTTP/1.1 200 OK" not in response or not response.endswith(b"ready"):
    raise RuntimeError("unexpected older HTTPS worker response: %r" % response)
thread.join(timeout=5)
if thread.is_alive() or "socket" not in third:
    raise RuntimeError("HTTPS pool blocked on a slow newest worker")
third["socket"].settimeout(4)
third["socket"].sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\n"
                        b"Connection: keep-alive\r\n\r\n")
head, body, mode = receive_one(third["socket"])
if b"HTTP/1.1 200 OK" not in head or body != b"ready" or mode != b"keep-alive":
    raise RuntimeError("unexpected resumed HTTPS response: %r" % head)
third["socket"].sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\n"
                        b"Connection: keep-alive\r\n\r\n")
head, body, mode = receive_one(third["socket"])
third["socket"].close()
if b"HTTP/1.1 200 OK" not in head or body != b"ready" or mode != b"close":
    raise RuntimeError("HTTPS worker request limit was not enforced: %r" % head)
oversized_pool_raw = socket.create_connection(("127.0.0.1", port), timeout=3)
oversized_pool = context.wrap_socket(oversized_pool_raw, server_hostname="localhost")
oversized_pool.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                       b"Content-Length: 100\r\nConnection: close\r\n\r\n")
response = b""
while True:
    chunk = oversized_pool.recv(4096)
    if not chunk:
        break
    response += chunk
oversized_pool.close()
if (b"HTTP/1.1 400 Bad Request" not in response or
        b"HTTP body exceeds limit" not in response):
    raise RuntimeError("configured HTTPS pool body limit was not enforced: %r" % response)
head, body, mode = receive_one(stalled[1])
stalled[1].close()
if b"HTTP/1.1 408 Request Timeout" not in head or mode != b"close":
    raise RuntimeError("HTTPS pool request deadline was not enforced: %r" % head)
PY
if ! wait "$SEED_SERVER_PID"; then
  echo "http-tls: Seed HTTPS server failed" >&2
  cat "$TMP/seed-server.log" >&2
  exit 1
fi
SEED_SERVER_PID=""
[ "$(cat "$TMP/seed-server.log")" = "ok" ] || {
  echo "http-tls: Seed server did not finish cleanly" >&2
  cat "$TMP/seed-server.log" >&2
  exit 1
}
GEN_PORT="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()')"
"$SEEDC" "$ROOT/http/tests/https_generic_server_test.sd" \
  "$TMP/https_generic_server" >/dev/null
chmod +x "$TMP/https_generic_server"
"$TMP/https_generic_server" "$GEN_PORT" "$TMP/server.pem" "$TMP/server.key" \
  >"$TMP/generic-server.log" 2>&1 &
GEN_SERVER_PID=$!
python3 - "$GEN_PORT" "$TMP" <<'PY'
import http.client, pathlib, ssl, sys, time
port = int(sys.argv[1])
root = pathlib.Path(sys.argv[2])
context = ssl.create_default_context(cafile=str(root / "ca.pem"))
body = b'{"operation_id":"op-https","payload":{"id":1}}'
headers = {
    "Authorization": "Bearer seed-test",
    "Content-Type": "application/json",
    "Idempotency-Key": "https-conn",
}
for attempt in range(50):
    try:
        connection = http.client.HTTPSConnection("localhost", port,
                                                  context=context, timeout=5)
        connection.request("POST", "/echo", body=body, headers=headers)
        response = connection.getresponse()
        payload = response.read()
        connection.close()
        if (response.status != 200 or b'"authorized":true' not in payload or
                b'"server":"seed"' not in payload):
            raise RuntimeError("unexpected generic HTTPS server response: %r %r" %
                               (response.status, payload))
        break
    except ConnectionRefusedError:
        time.sleep(0.05)
else:
    raise RuntimeError("Seed HTTPS primitive server did not start")
PY
if ! wait "$GEN_SERVER_PID"; then
  echo "http-tls: Seed HTTPS primitive server failed" >&2
  cat "$TMP/generic-server.log" >&2
  exit 1
fi
GEN_SERVER_PID=""
[ "$(cat "$TMP/generic-server.log")" = "ok" ] || {
  echo "http-tls: Seed HTTPS primitive server did not finish cleanly" >&2
  cat "$TMP/generic-server.log" >&2
  exit 1
}
echo "http-tls: ok"
