#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: net_dns_wire.sh /path/to/seedc}"
TMP="$(mktemp -d)"
SERVER_PID=""
cleanup() {
  if [ -n "$SERVER_PID" ]; then
    kill "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  rm -rf "$TMP"
}
trap cleanup EXIT

python3 - "$TMP" <<'PY' >"$TMP/server.log" 2>&1 &
import pathlib, socket, struct, sys, threading
root = pathlib.Path(sys.argv[1])
def wire_name(name):
    return b"".join(bytes((len(label),)) + label.encode("ascii")
                    for label in name.split(".")) + b"\0"
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("127.0.0.1", 0))
(root / "port").write_text(str(sock.getsockname()[1]))
http_sock = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)
try:
    http_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    http_sock.bind(("::1", 0))
    http_sock.listen(8)
    (root / "http-port").write_text(str(http_sock.getsockname()[1]))
except OSError:
    (root / "http-port").write_text("0")
    http_sock.close()
    http_sock = None
def serve_http():
    while True:
        client, _ = http_sock.accept()
        try:
            client.recv(4096)
            client.sendall(b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nipv6-eof")
            client.shutdown(socket.SHUT_WR)
        finally:
            client.close()
if http_sock is not None:
    threading.Thread(target=serve_http, daemon=True).start()
while True:
    query, peer = sock.recvfrom(4096)
    if len(query) < 17:
        continue
    pos = 12
    while pos < len(query) and query[pos] != 0:
        pos += 1 + query[pos]
    if pos + 5 > len(query):
        continue
    question_end = pos + 5
    question = bytearray(query[12:question_end])
    qtype = struct.unpack("!H", query[pos + 1:pos + 3])[0]
    name_parts = []
    cursor = 12
    while cursor < pos and query[cursor]:
        size = query[cursor]
        name_parts.append(query[cursor + 1:cursor + 1 + size].decode("ascii"))
        cursor += size + 1
    name = ".".join(name_parts).lower()
    if name == "mismatch.example":
        question[1] = ord("x")
    elif name == "badptr.example":
        question[0:2] = b"\xc0\x0c"
    elif name == "badlabel.example":
        question[0] = 64
    flags = 0x0180 if name == "badqr.example" else 0x8180
    answer = b""
    answer_count = 0
    if flags & 0x8000:
        if name in ("alias.example", "loop.example"):
            target = "alpha.example" if name == "alias.example" else name
            data = wire_name(target)
            answer_type = 5
        elif qtype == 1:
            data = bytes((203, 0, 113, 7))
            answer_type = qtype
        elif qtype == 28:
            if name == "web.example":
                data = bytes.fromhex("00000000000000000000000000000001")
            else:
                data = bytes.fromhex("20010db8000000000000000000000007")
            answer_type = qtype
        else:
            data = b""
        if data:
            answer = (b"\xc0\x0c" + struct.pack("!HHIH", answer_type, 1, 60, len(data)) + data)
            answer_count = 1
    header = query[:2] + struct.pack("!HHHHH", flags, 1, answer_count, 0, 0)
    sock.sendto(header + question + answer, peer)
PY
SERVER_PID=$!
for _ in $(seq 1 100); do
  [ -s "$TMP/port" ] && break
  kill -0 "$SERVER_PID" 2>/dev/null || { cat "$TMP/server.log" >&2; exit 1; }
  sleep 0.01
done
[ -s "$TMP/port" ] && [ -s "$TMP/http-port" ] || {
  echo "DNS fixture did not start" >&2
  exit 1
}

"$SEEDC" "$ROOT/net/tests/net_dns_wire_test.sd" "$TMP/net_dns_wire_test" \
  >/dev/null
chmod +x "$TMP/net_dns_wire_test"
"$TMP/net_dns_wire_test" "$(cat "$TMP/port")" "$(cat "$TMP/http-port")" \
  >"$TMP/result"
[ "$(cat "$TMP/result")" = "ok" ] || {
  cat "$TMP/result" >&2
  echo "DNS wire test returned an unexpected result" >&2
  exit 1
}
echo "net-dns-wire: A/AAAA, CNAME bounds, malformed packets and IPv6 HTTP ok"
