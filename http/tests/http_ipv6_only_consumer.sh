#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: http_ipv6_only_consumer.sh /path/to/seedc}"
command -v unshare >/dev/null || { echo "skip IPv6-only consumer (unshare unavailable)"; exit 0; }
TMP="$(mktemp -d)"
cleanup() {
  local rc=$?
  if [ "$rc" -ne 0 ] && [ -f "$TMP/test.log" ]; then
    cat "$TMP/test.log" >&2
  fi
  rm -rf "$TMP"
  return "$rc"
}
trap cleanup EXIT

"$SEEDC" "$ROOT/http/tests/http_ipv6_only_consumer_test.sd" \
  "$TMP/http_ipv6_only_consumer" >/dev/null
chmod +x "$TMP/http_ipv6_only_consumer"
cat > "$TMP/resolv.conf" <<'EOF'
nameserver 127.0.0.1
options timeout:1 attempts:1 ndots:1
EOF
cat > "$TMP/nsswitch.conf" <<'EOF'
hosts: files dns
EOF
cat > "$TMP/hosts" <<'EOF'
127.0.0.1 localhost
::1 localhost ip6-localhost ip6-loopback
EOF
cat > "$TMP/consumer.py" <<'PY'
import fcntl
import ipaddress
import socket
import struct
import subprocess
import sys
import threading

client = sys.argv[1]
resolv_conf, nsswitch_conf, hosts_file = sys.argv[2:]

# Override resolver files only in this mount namespace.
subprocess.run(["mount", "--make-rprivate", "/"], check=True)
for source, target in ((resolv_conf, "/etc/resolv.conf"),
                       (nsswitch_conf, "/etc/nsswitch.conf"),
                       (hosts_file, "/etc/hosts")):
    subprocess.run(["mount", "--bind", source, target], check=True)

# The test uses its own network namespace. Bring up only loopback so IPv4 DNS
# reaches the local responder while the actual HTTP endpoint is IPv6-only.
control = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
ifreq = struct.pack("16sH22x", b"lo", 0)
flags = struct.unpack_from("H", fcntl.ioctl(control, 0x8913, ifreq), 16)[0]
fcntl.ioctl(control, 0x8914,
            struct.pack("16sH22x", b"lo", flags | 1))
control.close()

queries = []
dns = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
dns.bind(("127.0.0.1", 53))
dns.settimeout(.2)
stopping = threading.Event()

def serve_dns():
    while not stopping.is_set():
        try:
            packet, peer = dns.recvfrom(4096)
        except socket.timeout:
            continue
        if len(packet) < 17:
            continue
        cursor = 12
        while cursor < len(packet) and packet[cursor] != 0:
            size = packet[cursor]
            cursor += size + 1
        if cursor + 5 > len(packet):
            continue
        question_end = cursor + 5
        qtype = struct.unpack_from("!H", packet, cursor + 1)[0]
        queries.append(qtype)
        question = packet[12:question_end]
        ident = packet[:2]
        if qtype == 28:
            flags = 0x8180
            answer = (b"\xc0\x0c" + struct.pack("!HHIH", 28, 1, 60, 16) +
                      ipaddress.IPv6Address("::1").packed)
            counts = struct.pack("!HHHH", 1, 1, 0, 0)
        else:
            # A lookup deliberately fails; http_get must then try AAAA.
            flags = 0x8183
            answer = b""
            counts = struct.pack("!HHHH", 1, 0, 0, 0)
        dns.sendto(ident + struct.pack("!H", flags) + counts + question +
                   answer, peer)

dns_thread = threading.Thread(target=serve_dns, daemon=True)
dns_thread.start()

http = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)
http.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
http.bind(("::1", 0))
http.listen(1)
port = http.getsockname()[1]

def serve_http():
    connection, _ = http.accept()
    with connection:
        request = connection.recv(4096)
        if b"GET /health HTTP/1.1" not in request:
            raise RuntimeError("unexpected IPv6 HTTP request: %r" % request)
        connection.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 12\r\n"
                           b"Connection: close\r\nContent-Type: text/plain\r\n"
                           b"\r\nipv6-only-ok")

http_thread = threading.Thread(target=serve_http, daemon=True)
http_thread.start()
try:
    result = subprocess.run([client, str(port)], capture_output=True,
                            text=True, timeout=8)
    http_thread.join(timeout=2)
    if result.returncode != 0 or result.stdout.strip() != "ok":
        raise RuntimeError("Seed IPv6-only client failed: %r %r" %
                           (result.stdout, result.stderr))
    if 1 not in queries or 28 not in queries or queries.index(1) > queries.index(28):
        raise RuntimeError("system resolver did not try A then AAAA: %r" % queries)
finally:
    stopping.set()
    dns.close()
    http.close()
print("http-ipv6-only: installed system resolver falls back from A to AAAA")
PY

if ! unshare --user --map-root-user --net --mount --fork \
  /usr/bin/python3 "$TMP/consumer.py" "$TMP/http_ipv6_only_consumer" \
  "$TMP/resolv.conf" "$TMP/nsswitch.conf" "$TMP/hosts" \
  >"$TMP/test.log" 2>&1; then
  cat "$TMP/test.log" >&2
  exit 1
fi
cat "$TMP/test.log"
