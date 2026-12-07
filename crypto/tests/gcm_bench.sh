#!/usr/bin/env bash
# GCM throughput gate for the TLS record path. run_differential.sd proves the
# digests match OpenSSL; this proves what a record costs per 16-byte block, and
# that the AES-NI path is really taken for every key size the library expands.
#
# The Seed bench is gcm_probe.sd concatenated with the library, because it
# compares the builtin against the private scalar AES. The C column is OpenSSL
# AES-128-CTR and AES-128-GCM on the same host.
#
# Gates: the builtin accepts 176, 208 and 240 byte schedules and agrees with the
# scalar path byte for byte; the keystream stays within MAX_RATIO of the C CTR
# row. The authenticated seal is reported against C too -- Seed GHASH is still
# table driven, so a seal further away than MAX_RATIO prints GAP and is counted,
# but does not fail the run unless STRICT=1.
set -u
set -o pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

MAX_RATIO="${MAX_RATIO:-2}"
STRICT="${STRICT:-0}"

bash "$ROOT/seed-lang/tools/seedbuild.sh" build "$ROOT/seed-lang/compiler/seedc.sd" \
  --out "$TMP/seedc" --cache "$TMP/cache" >/dev/null || exit 1
chmod +x "$TMP/seedc"

cc -O2 -o "$TMP/bench_c" "$HERE/gcm_bench.c" -lcrypto || exit 1
cat "$HERE/../src/crypto.sd" "$HERE/gcm_probe.sd" > "$TMP/bench.sd"
"$TMP/seedc" "$TMP/bench.sd" "$TMP/bench" || exit 1
chmod +x "$TMP/bench"

"$TMP/bench_c" > "$TMP/c.txt" || exit 1
"$TMP/bench" > "$TMP/seed.txt" || exit 1

row() { grep "^$1 $2 " "$3" | tail -1; }
field() { echo "$1" | cut -d' ' -f"$2"; }

fails=0
gaps=0
echo "hardware path (aesni_encrypt_blocks accepted, scalar parity, ns per block)"
echo "  suite   accepted   parity   ns/block"
for bits in 128 192 256; do
  acc=$(field "$(row aesni "$bits" "$TMP/seed.txt")" 4)
  par=$(field "$(row parity "$bits" "$TMP/seed.txt")" 4)
  ns=$(field "$(row aesni "$bits" "$TMP/seed.txt")" 5)
  if [ "$acc" != 1 ] || [ "$par" != 1 ]; then
    echo "  AES-$bits   ${acc:-?}        ${par:-?}       $ns   FAIL"
    fails=$((fails + 1))
  else
    echo "  AES-$bits   $acc           $par         $ns"
  fi
done

echo "record cost (ns per 16-byte block, C = OpenSSL AES-128 on this host)"
echo "  record   blocks   C-ctr   C-gcm   seed-ctr   seed-gcm   ctr/C   gcm/C"
for kb in 1 4 16; do
  blocks=$((kb * 64))
  cctr=$(field "$(row ctr "$kb" "$TMP/c.txt")" 4)
  cgcm=$(field "$(row gcm "$kb" "$TMP/c.txt")" 4)
  sctr=$(field "$(grep "^stream 128 $blocks " "$TMP/seed.txt" | tail -1)" 5)
  sgcm=$(field "$(grep "^seal 128 $blocks " "$TMP/seed.txt" | tail -1)" 5)
  if [ -z "$cctr" ] || [ -z "$sctr" ] || [ -z "$sgcm" ]; then
    echo "  FAIL: no joined row for the $kb KiB record"
    fails=$((fails + 1))
    continue
  fi
  printf '  %4s KiB   %6s   %5s   %5s   %8s   %8s   %d%%     %d%%\n' \
    "$kb" "$blocks" "$cctr" "$cgcm" "$sctr" "$sgcm" \
    $((sctr * 100 / cctr)) $((sgcm * 100 / cgcm))
  if [ "$sctr" -gt $((cctr * MAX_RATIO)) ]; then
    echo "  FAIL: the $kb KiB keystream is more than ${MAX_RATIO}x the C CTR row"
    fails=$((fails + 1))
  fi
  if [ "$sgcm" -gt $((cgcm * MAX_RATIO)) ]; then
    echo "  GAP: the $kb KiB authenticated seal is more than ${MAX_RATIO}x the C GCM row"
    echo "       (GHASH is table driven; the fold, not AES-NI, is what is left)"
    gaps=$((gaps + 1))
  fi
done

if [ "$STRICT" = 1 ] && [ "$gaps" != 0 ]; then
  echo "gcm bench: STRICT=1 turns the seal gap into a failure"
  fails=$((fails + gaps))
fi
if [ "$fails" = 0 ]; then
  echo "gcm bench: ok ($gaps gap(s) reported)"
  exit 0
fi
echo "gcm bench: $fails failure(s), $gaps gap(s)" >&2
exit 1
