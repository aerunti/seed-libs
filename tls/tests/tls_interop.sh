#!/usr/bin/env bash
# Interop gate for seed-libs/tls: the client has to complete TLS handshakes against
# OpenSSL, not against itself. Four servers come up on loopback, one that
# speaks 1.3 (and 1.2 if asked) with an RSA leaf, one frozen at 1.2 so that the
# older protocol version has a peer that cannot be satisfied by a 1.3 fallback, one
# whose leaf is ECDSA over P-384 and one whose certificate chain is three deep and
# trusted only in the middle.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:-}"
[ -x "$SEEDC" ] || { echo "usage: tls_interop.sh /path/to/seedc" >&2; exit 2; }
command -v openssl >/dev/null || { echo "tls-interop: openssl CLI required" >&2; exit 2; }
command -v python3 >/dev/null || { echo "tls-interop: python3 required" >&2; exit 2; }
TMP="$(mktemp -d)"
SERVER_PID=""
cleanup() {
  if [ -n "$SERVER_PID" ]; then kill "$SERVER_PID" 2>/dev/null || true; fi
  if [ "${KEEP_TLS_INTEROP_TMP:-0}" = 1 ]; then
    echo "tls-interop: preserved $TMP"
  else
    rm -rf "$TMP"
  fi
}
trap cleanup EXIT

# A CA that signs a localhost certificate, and a second CA that signs the same
# request: the client has to tell the two apart by the chain alone.
openssl req -x509 -newkey rsa:2048 -nodes -keyout "$TMP/ca.key" \
  -out "$TMP/ca.pem" -days 2 -subj "/CN=Seed TLS test CA" \
  -addext "basicConstraints=critical,CA:TRUE" \
  -addext "keyUsage=critical,keyCertSign,cRLSign" >/dev/null 2>&1
openssl req -newkey rsa:2048 -nodes -keyout "$TMP/server.key" \
  -out "$TMP/server.csr" -subj "/CN=localhost" >/dev/null 2>&1
cat >"$TMP/server.ext" <<'EOF'
subjectAltName=DNS:localhost
extendedKeyUsage=serverAuth
keyUsage=digitalSignature,keyEncipherment
EOF
openssl x509 -req -in "$TMP/server.csr" -CA "$TMP/ca.pem" \
  -CAkey "$TMP/ca.key" -CAcreateserial -out "$TMP/server.pem" \
  -days 2 -extfile "$TMP/server.ext" >/dev/null 2>&1
openssl req -x509 -newkey rsa:2048 -nodes -keyout "$TMP/other.key" \
  -out "$TMP/other-ca.pem" -days 2 -subj "/CN=Other test CA" \
  -addext "basicConstraints=critical,CA:TRUE" \
  -addext "keyUsage=critical,keyCertSign,cRLSign" >/dev/null 2>&1
openssl x509 -req -in "$TMP/server.csr" -CA "$TMP/other-ca.pem" \
  -CAkey "$TMP/other.key" -CAcreateserial -out "$TMP/other.pem" \
  -days 2 -extfile "$TMP/server.ext" >/dev/null 2>&1
openssl x509 -outform der -in "$TMP/ca.pem" -out "$TMP/ca.der"
openssl x509 -outform der -in "$TMP/other-ca.pem" -out "$TMP/other-ca.der"

# The certificates the production gateway serves are ECDSA over P-384 with
# SHA-384, a different curve and a different signature scheme from every key
# above, so a handshake has to complete against a leaf of that curve too.
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:secp384r1 -nodes \
  -keyout "$TMP/ec-ca.key" -out "$TMP/ec-ca.pem" -days 2 -sha384 \
  -subj "/CN=Seed TLS test EC CA" \
  -addext "basicConstraints=critical,CA:TRUE" \
  -addext "keyUsage=critical,keyCertSign,cRLSign" >/dev/null 2>&1
openssl req -newkey ec -pkeyopt ec_paramgen_curve:secp384r1 -nodes \
  -keyout "$TMP/ec-server.key" -out "$TMP/ec-server.csr" \
  -subj "/CN=localhost" >/dev/null 2>&1
openssl x509 -req -in "$TMP/ec-server.csr" -CA "$TMP/ec-ca.pem" \
  -CAkey "$TMP/ec-ca.key" -CAcreateserial -out "$TMP/ec-server.pem" \
  -days 2 -sha384 -extfile "$TMP/server.ext" >/dev/null 2>&1
openssl x509 -outform der -in "$TMP/ec-ca.pem" -out "$TMP/ec-ca.der"

# A chain three deep, in the shape the public web actually arrives in: a root, an
# intermediate signed by it and a leaf signed by the intermediate. The client is
# given the intermediate as its anchor, so it has to stop there and let the root
# it was never asked for sit at the end of the list.
cat >"$TMP/ca.ext" <<'EOF'
basicConstraints=critical,CA:TRUE
keyUsage=critical,keyCertSign,cRLSign
EOF
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
  -keyout "$TMP/deep-root.key" -out "$TMP/deep-root.pem" -days 2 \
  -subj "/CN=Seed TLS deep root" \
  -addext "basicConstraints=critical,CA:TRUE" \
  -addext "keyUsage=critical,keyCertSign,cRLSign" >/dev/null 2>&1
openssl req -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
  -keyout "$TMP/deep-int.key" -out "$TMP/deep-int.csr" \
  -subj "/CN=Seed TLS deep intermediate" >/dev/null 2>&1
openssl x509 -req -in "$TMP/deep-int.csr" -CA "$TMP/deep-root.pem" \
  -CAkey "$TMP/deep-root.key" -CAcreateserial -out "$TMP/deep-int.pem" \
  -days 2 -sha256 -extfile "$TMP/ca.ext" >/dev/null 2>&1
openssl req -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
  -keyout "$TMP/deep-server.key" -out "$TMP/deep-server.csr" \
  -subj "/CN=localhost" >/dev/null 2>&1
openssl x509 -req -in "$TMP/deep-server.csr" -CA "$TMP/deep-int.pem" \
  -CAkey "$TMP/deep-int.key" -CAcreateserial -out "$TMP/deep-server.pem" \
  -days 2 -sha256 -extfile "$TMP/server.ext" >/dev/null 2>&1
cat "$TMP/deep-server.pem" "$TMP/deep-int.pem" "$TMP/deep-root.pem" \
  >"$TMP/deep-chain.pem"
openssl x509 -outform der -in "$TMP/deep-int.pem" -out "$TMP/deep-int.der"
openssl x509 -outform der -in "$TMP/server.pem" -out "$TMP/server.der"

python3 - "$TMP" <<'PY' >"$TMP/server.log" 2>&1 &
import http.server, pathlib, ssl, sys, threading
root = pathlib.Path(sys.argv[1])
class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = b"tls interop ok" if self.path == "/ok" else (
            b"second response" if self.path == "/second" else b"not found")
        status = 200 if body != b"not found" else 404
        self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)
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
modern = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
modern.load_cert_chain(root / "server.pem", root / "server.key")
modern.minimum_version = ssl.TLSVersion.TLSv1_2
server = Server(("127.0.0.1", 0), Handler)
server.tls_context = modern
(root / "port").write_text(str(server.server_address[1]))
# Frozen at 1.2: the client has to reach this peer with the older records, the older
# key schedule and a ServerKeyExchange, because nothing else can answer here.
old = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
old.load_cert_chain(root / "server.pem", root / "server.key")
old.minimum_version = ssl.TLSVersion.TLSv1_2
old.maximum_version = ssl.TLSVersion.TLSv1_2
old_server = Server(("127.0.0.1", 0), Handler)
old_server.tls_context = old
(root / "old-port").write_text(str(old_server.server_address[1]))
threading.Thread(target=old_server.serve_forever, daemon=True).start()
# A leaf on P-384: its CertificateVerify is scheme 0x0503 and the digest under it
# is SHA-384, which is the case the production gateway's certificates are.
ec = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ec.load_cert_chain(root / "ec-server.pem", root / "ec-server.key")
ec.minimum_version = ssl.TLSVersion.TLSv1_3
ec_server = Server(("127.0.0.1", 0), Handler)
ec_server.tls_context = ec
(root / "ec-port").write_text(str(ec_server.server_address[1]))
threading.Thread(target=ec_server.serve_forever, daemon=True).start()
# Three certificates deep, the whole chain in the file so the peer sends the root
# it was not asked for: the client's anchor is the one in the middle.
deep = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
deep.load_cert_chain(root / "deep-chain.pem", root / "deep-server.key")
deep.minimum_version = ssl.TLSVersion.TLSv1_3
deep_server = Server(("127.0.0.1", 0), Handler)
deep_server.tls_context = deep
(root / "deep-port").write_text(str(deep_server.server_address[1]))
threading.Thread(target=deep_server.serve_forever, daemon=True).start()
server.serve_forever()
PY
SERVER_PID=$!
for _ in $(seq 1 250); do
  [ -s "$TMP/port" ] && [ -s "$TMP/old-port" ] && [ -s "$TMP/ec-port" ] &&
    [ -s "$TMP/deep-port" ] && break
  kill -0 "$SERVER_PID" 2>/dev/null || { cat "$TMP/server.log" >&2; exit 1; }
  sleep 0.02
done
[ -s "$TMP/port" ] || { echo "tls-interop: TLS 1.3 server did not start" >&2; exit 1; }
[ -s "$TMP/old-port" ] || { echo "tls-interop: TLS 1.2 server did not start" >&2; exit 1; }
[ -s "$TMP/ec-port" ] || { echo "tls-interop: EC P-384 server did not start" >&2; exit 1; }
[ -s "$TMP/deep-port" ] || { echo "tls-interop: the deep chain server did not start" >&2; exit 1; }

"$SEEDC" "$ROOT/tls/tests/tls_interop.sd" "$TMP/tls_interop" >/dev/null
chmod +x "$TMP/tls_interop"
# The test reports what it saw on stdout and its reason on stderr. A non-zero
# exit would otherwise drop the captured stdout with set -e, which is exactly the
# one line that says which check failed, so the status is taken apart here.
set +e
output="$("$TMP/tls_interop" \
  "$(cat "$TMP/port"),$(cat "$TMP/old-port"),$(cat "$TMP/ec-port"),$(cat "$TMP/deep-port")" \
  "$(od -An -tx1 -v "$TMP/ca.der" | tr -d ' \n'),$(od -An -tx1 -v "$TMP/other-ca.der" | tr -d ' \n'),$(od -An -tx1 -v "$TMP/ec-ca.der" | tr -d ' \n'),$(od -An -tx1 -v "$TMP/deep-int.der" | tr -d ' \n'),$(od -An -tx1 -v "$TMP/server.der" | tr -d ' \n')")"
status=$?
set -e
[ $status -eq 0 ] || { echo "tls-interop: client exit $status, said: $output" >&2; exit 1; }
[ "$output" = "ok" ] || { echo "tls-interop: unexpected output: $output" >&2; exit 1; }
echo "tls-interop: ok"
