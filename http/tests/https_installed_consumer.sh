#!/usr/bin/env bash
set -euo pipefail

SEED="${1:?usage: https_installed_consumer.sh /path/to/seed}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TMP="$(mktemp -d)"
server_pid=""
cleanup() {
  if [ -n "$server_pid" ]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  rm -rf "$TMP"
}
trap cleanup EXIT

PROJECT="$TMP/https-consumer"
mkdir -p "$PROJECT/src/http/src" "$PROJECT/src/net/src"
cp "$ROOT/examples/https/seed.toml" "$PROJECT/seed.toml"
cp "$ROOT/examples/https/src/main.sd" "$PROJECT/src/main.sd"
cp "$ROOT/http/seed.toml" "$PROJECT/src/http/seed.toml"
cp "$ROOT/http/src/http.sd" "$PROJECT/src/http/src/http.sd"
cp "$ROOT/http/src/http_tls.sd" "$PROJECT/src/http/src/http_tls.sd"
cp "$ROOT/net/seed.toml" "$PROJECT/src/net/seed.toml"
cp "$ROOT/net/src/net.sd" "$PROJECT/src/net/src/net.sd"

export SEED_STORE="$TMP/store"
export XDG_CACHE_HOME="$TMP/cache"
if ! (cd "$PROJECT" && "$SEED" pkg resolve && "$SEED" pkg install &&
      "$SEED" pkg verify && "$SEED" check && "$SEED" build) >"$TMP/build.log" 2>&1; then
  cat "$TMP/build.log" >&2
  exit 1
fi

mkdir -p "$TMP/certs"
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -keyout "$TMP/certs/ca.key" \
  -out "$TMP/certs/ca.pem" -subj '/CN=Seed HTTPS Consumer Test CA' \
  -addext 'basicConstraints=critical,CA:TRUE' \
  -addext 'keyUsage=critical,keyCertSign,cRLSign' >/dev/null 2>&1
openssl req -newkey rsa:2048 -nodes -keyout "$TMP/certs/server.key" \
  -out "$TMP/certs/server.csr" -subj '/CN=localhost' >/dev/null 2>&1
cat > "$TMP/certs/server.ext" <<'EOF'
subjectAltName=DNS:localhost,IP:127.0.0.1,IP:0:0:0:0:0:0:0:1
extendedKeyUsage=serverAuth
keyUsage=digitalSignature,keyEncipherment
EOF
openssl x509 -req -in "$TMP/certs/server.csr" -CA "$TMP/certs/ca.pem" \
  -CAkey "$TMP/certs/ca.key" -CAcreateserial -days 2 -sha256 \
  -extfile "$TMP/certs/server.ext" -out "$TMP/certs/server.pem" >/dev/null 2>&1

port="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')"
(cd "$PROJECT" && "$SEED" run -- serve "$port" "$TMP/certs/server.pem" "$TMP/certs/server.key") >"$TMP/server.log" 2>&1 &
server_pid=$!
sleep 0.1
if ! kill -0 "$server_pid" 2>/dev/null; then
  cat "$TMP/server.log" >&2
  exit 1
fi

ready=0
for _ in $(seq 1 50); do
  if (cd "$PROJECT" && "$SEED" run -- get "https://localhost:$port/health" "$TMP/certs/ca.pem") >"$TMP/client.log" 2>&1; then
    ready=1
    break
  fi
  if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
  sleep 0.1
done
if [ "$ready" != 1 ]; then
  cat "$TMP/server.log" "$TMP/client.log" >&2
  exit 1
fi
if [ "$(tail -n 1 "$TMP/client.log")" != "https-ready" ]; then
  cat "$TMP/client.log" >&2
  exit 1
fi
if ! wait "$server_pid"; then
  cat "$TMP/server.log" "$TMP/client.log" >&2
  exit 1
fi
server_pid=""
if [ "$(tail -n 1 "$TMP/server.log")" != "https-consumer-server-ok" ]; then
  cat "$TMP/server.log" >&2
  exit 1
fi

port6="$(python3 -c 'import socket; s=socket.socket(socket.AF_INET6); s.bind(("::1",0)); print(s.getsockname()[1]); s.close()' 2>/dev/null || echo 0)"
if [ "$port6" = 0 ]; then
  echo 'skip installed HTTPS IPv6 consumer (::1 unavailable)'
else
  (cd "$PROJECT" && "$SEED" run -- serve6 "$port6" \
    "$TMP/certs/server.pem" "$TMP/certs/server.key") >"$TMP/server6.log" 2>&1 &
  server_pid=$!
  sleep 0.1
  if ! kill -0 "$server_pid" 2>/dev/null; then
    cat "$TMP/server6.log" >&2
    exit 1
  fi
  ready=0
  for _ in $(seq 1 50); do
    if (cd "$PROJECT" && "$SEED" run -- get \
      "https://[::1]:$port6/health" "$TMP/certs/ca.pem") >"$TMP/client6.log" 2>&1; then
      ready=1
      break
    fi
    if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
    sleep 0.1
  done
  if [ "$ready" != 1 ] ||
     [ "$(tail -n 1 "$TMP/client6.log")" != "https-ready" ]; then
    cat "$TMP/server6.log" "$TMP/client6.log" >&2
    exit 1
  fi
  if ! wait "$server_pid"; then
    cat "$TMP/server6.log" "$TMP/client6.log" >&2
    exit 1
  fi
  server_pid=""
  if [ "$(tail -n 1 "$TMP/server6.log")" != "https-consumer-server-ok" ]; then
    cat "$TMP/server6.log" >&2
    exit 1
  fi
fi
echo 'ok installed HTTPS consumer (project install, IPv4 + IPv6 client/server)'
