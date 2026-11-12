#!/usr/bin/env bash
# Build the seed-core compiler and run every seed-lib test.
# Tests are compiled directly (not through the artifact cache) to keep the test
# run independent of any cached entry; the cache key itself does cover the
# transitive import closure (pinned by seed-core tests/seedbuild.sh step 5b).
set -u
set -o pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
CORE="$ROOT/../seed-core"

if [ ! -d "$CORE" ]; then
  echo "seed-lib: missing sibling $CORE" >&2
  exit 1
fi
if ! TMP="$(mktemp -d)"; then
  echo "seed-lib: failed to create a temporary directory" >&2
  exit 1
fi
trap 'rm -rf "$TMP"' EXIT

echo "seed-lib: building seedc from $CORE"
if ! bash "$CORE/tools/seedbuild.sh" build "$CORE/experiments/r8/seedc.sd" \
     --out "$TMP/seedc" --cache "$TMP/cache" >"$TMP/build.out" 2>"$TMP/build.err"; then
  echo "seed-lib: compiler build failed" >&2
  cat "$TMP/build.err" >&2
  exit 1
fi
chmod +x "$TMP/seedc"

pass=0
fail=0
for name in text cli fs; do
  src="$ROOT/$name/tests/${name}_test.sd"
  elf="$TMP/${name}_test"
  if ! "$TMP/seedc" "$src" "$elf" 2>"$TMP/$name.err"; then
    echo "FAIL $name (compile)"
    sed 's/^/  /' "$TMP/$name.err"
    fail=$((fail + 1))
    continue
  fi
  chmod +x "$elf"
  if ! out="$(cd "$TMP" && "./${name}_test" 2>"$TMP/$name.run.err")"; then
    echo "FAIL $name (run)"
    sed 's/^/  /' "$TMP/$name.run.err"
    fail=$((fail + 1))
    continue
  fi
  if [ "$out" != "ok" ]; then
    echo "FAIL $name (output): $out"
    fail=$((fail + 1))
    continue
  fi
  echo "ok $name"
  pass=$((pass + 1))
done

echo "seed-lib: pass=$pass fail=$fail"
[ "$fail" -eq 0 ] || exit 1
