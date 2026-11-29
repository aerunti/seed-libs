#!/usr/bin/env bash
# Handshake against the certificate the production gateway really serves. This is
# not part of the automated gate: it needs egress, a name that resolves and a
# certificate that expires. It answers the one question a loopback OpenSSL server
# cannot -- whether the chain served in production reaches the anchor shipped for
# it.
#
#   bash seed-libs/tls/probe/gateway.sh HOST [port] [root-pem]
#
# HOST is not defaulted: the point of this probe is a name the operator
# actually serves, and a hardcoded one in a public repo is an address
# nobody can rotate. GATEWAY_HOST carries it across runs.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${SEEDC:-$ROOT/../seed-lang/.build/seedc-native}"
[ -x "$SEEDC" ] || { echo "gateway: set SEEDC to a seedc build" >&2; exit 2; }
HOST="${1:-${GATEWAY_HOST:-}}"
[ -n "$HOST" ] || { echo "gateway: pass a host, or set GATEWAY_HOST" >&2; exit 2; }
PORT="${2:-443}"
PEM="${3:-}"
ANCHOR=""
if [ -n "$PEM" ]; then
  ANCHOR=$(openssl x509 -in "$PEM" -outform der | od -An -tx1 -v | tr -d ' \n')
else
  for f in /etc/ssl/certs/*.pem; do
    case "$(openssl x509 -in "$f" -noout -subject 2>/dev/null || true)" in
      *"Root X2"*) ANCHOR=$(openssl x509 -in "$f" -outform der | od -An -tx1 -v | tr -d ' \n');;
    esac
    [ -n "$ANCHOR" ] && break
  done
fi
[ -n "$ANCHOR" ] || { echo "gateway: no ISRG Root X2 found; pass a pem" >&2; exit 2; }
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
"$SEEDC" "$ROOT/tls/probe/gateway.sd" "$TMP/gateway" >/dev/null
chmod +x "$TMP/gateway"
"$TMP/gateway" "$HOST" "$PORT" "$ANCHOR"
