#!/usr/bin/env bash
# Full-output differential test: the same cases through the pure-Seed
# primitives and through OpenSSL, byte for byte. Needs cc and libcrypto; it is
# not part of `make tests` because it links OpenSSL, and the protocol path must
# not.
set -u
set -o pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

bash "$ROOT/seed-core/tools/seedbuild.sh" build "$ROOT/seed-core/compiler/seedc.sd" \
  --out "$TMP/seedc" --cache "$TMP/cache" >/dev/null || exit 1
chmod +x "$TMP/seedc"

cc -O2 -o "$TMP/openssl" "$HERE/differential.c" -lcrypto || exit 1
"$TMP/seedc" "$HERE/differential.sd" "$TMP/seed" || exit 1
chmod +x "$TMP/seed"
"$TMP/seedc" "$HERE/differential.sd" "$TMP/seed_opt" opt || exit 1
chmod +x "$TMP/seed_opt"
cat "$HERE/../src/crypto.sd" "$HERE/ghash_clmul.sd" > "$TMP/ghash_clmul.sd"
"$TMP/seedc" "$TMP/ghash_clmul.sd" "$TMP/ghash_clmul" || exit 1
"$TMP/seedc" "$TMP/ghash_clmul.sd" "$TMP/ghash_clmul_opt" opt || exit 1
chmod +x "$TMP/ghash_clmul" "$TMP/ghash_clmul_opt"
"$TMP/ghash_clmul" || exit 1
"$TMP/ghash_clmul_opt" || exit 1

"$TMP/seed" > "$TMP/seed.txt"
"$TMP/seed_opt" > "$TMP/seed_opt.txt"
"$TMP/openssl" > "$TMP/openssl.txt"
if diff -u "$TMP/openssl.txt" "$TMP/seed.txt" > "$TMP/diff.txt" &&
   diff -u "$TMP/openssl.txt" "$TMP/seed_opt.txt" >> "$TMP/diff.txt"; then
  echo "differential: ok ($(wc -l < "$TMP/seed.txt") cases match OpenSSL in default and opt modes)"
else
  head -40 "$TMP/diff.txt" >&2
  echo "differential: MISMATCH" >&2
  exit 1
fi
