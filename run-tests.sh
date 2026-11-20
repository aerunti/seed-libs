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
for name in text cli fs scan json; do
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

# The N7a CLI consumer, built twice through seedbuild: the first build must be a
# miss and the second a hit, which is ROADMAP item 14's "cached build of a
# library consumer" with a real consumer (the imports are text/, cli/ and fs/).
echo "seed-lib: packaging path — sortfield through seedbuild"
sf_first="$(bash "$CORE/tools/seedbuild.sh" build "$ROOT/sortfield.sd" \
             --out "$TMP/sf_pkg" --cache "$TMP/cache" 2>&1)"
case "$sf_first" in
  *"miss"*) pass=$((pass + 1)) ;;
  *) echo "FAIL sortfield packaging: first build was not a miss: $sf_first"
     fail=$((fail + 1)) ;;
esac
sf_second="$(bash "$CORE/tools/seedbuild.sh" build "$ROOT/sortfield.sd" \
              --out "$TMP/sf_pkg" --cache "$TMP/cache" 2>&1)"
case "$sf_second" in
  *"hit"*) pass=$((pass + 1)) ;;
  *) echo "FAIL sortfield packaging: second build was not a hit: $sf_second"
     fail=$((fail + 1)) ;;
esac

# The N7a CLI consumer: build it once and check its behaviour at the shell
# level, because exit codes and argv handling are what a tool promises.
echo "seed-lib: building sortfield (the file/text tool)"
if ! "$TMP/seedc" "$ROOT/sortfield.sd" "$TMP/sortfield" 2>"$TMP/sf.err"; then
  echo "FAIL sortfield (compile)"
  sed 's/^/  /' "$TMP/sf.err"
  fail=$((fail + 1))
else
  chmod +x "$TMP/sortfield"
  printf 'b 2\na 9\nc 1\n' > "$TMP/sf_in.txt"
  sf_case() { # sf_case NAME EXPECTED_RC EXPECTED_OUT ARGS...
    local name="$1" want_rc="$2" want_out="$3"; shift 3
    local rc=0 out
    out="$(cd "$TMP" && ./sortfield "$@" 2>&1)" || rc=$?
    if [ "$rc" != "$want_rc" ]; then
      echo "FAIL sortfield/$name: exit $rc, want $want_rc"
      fail=$((fail + 1)); return
    fi
    if [ "$out" != "$want_out" ]; then
      echo "FAIL sortfield/$name: output [$out], want [$want_out]"
      fail=$((fail + 1)); return
    fi
    pass=$((pass + 1))
  }
  sf_case "field0" 0 "$(printf 'a 9\nb 2\nc 1')" sf_in.txt
  sf_case "field1" 0 "$(printf 'c 1\nb 2\na 9')" --field 1 sf_in.txt
  sf_case "missing" 3 "sortfield: /nope: not found" /nope
  sf_case "no-args" 2 "sortfield: expected exactly one FILE"
  sf_case "bad-field" 2 "sortfield: --field needs a number" --field x sf_in.txt
  sf_case "help" 0 "usage: sortfield [--field N] [--count] FILE" -h
  printf 'a 1\nb 2\na 3\n' > "$TMP/sf_c.txt"
  sf_case "count" 0 "$(printf '2 a\n1 b')" --count --field 0 sf_c.txt
  echo "ok sortfield"
fi

echo "seed-lib: pass=$pass fail=$fail"
[ "$fail" -eq 0 ] || exit 1
