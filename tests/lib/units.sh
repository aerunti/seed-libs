#!/usr/bin/env bash
# units.sh - one package unit-test loop for every seed-libs target runner.
#
# Source this file, then call `run_units ROOT COMPILER [TARGET] [TIMEOUT]`.
# ROOT is the seed-libs checkout, TMP is scratch, and the caller owns the
# pass/fail counters.  The package list is tests/units.txt; RUN_UNITS_EXTRA appends
# target-specific packages (the arm64 gate adds `io`), and RUN_UNITS_OVERLAY
# names a tree whose <pkg>/tests/<pkg>_test.sd shadows the checkout (the arm64
# gate swaps io_macos.sd in as io.sd there).
#
# COMPILER accepts `SRC OUT [TARGET]`; TARGET is empty for a host compiler.
# TIMEOUT is seconds per compile/run, 0 for none.  RUN_UNITS_SIGN=1 ad-hoc
# signs the output (macOS Mach-O).
#
# The contract per package is the one both runners already used: the binary
# compiles, runs, and prints exactly `ok`.

run_units() {
  local root="$1" compiler="$2" target="${3:-}" tmo="${4:-0}"
  local list pkg src bin rc out
  # The explicit list is the default because target gates append packages and
  # overlay one (io). Setting SEED_UNITS_DISCOVER=1 discovers every
  # <pkg>/tests/<pkg>_test.sd instead; a missing units.txt falls back to it.
  if [ "${SEED_UNITS_DISCOVER:-0}" = "1" ] || [ ! -f "$root/tests/units.txt" ]; then
    list="$(cd "$root" && for d in */; do
      pkg="${d%/}"
      if [ -f "$pkg/tests/${pkg}_test.sd" ]; then printf '%s\n' "$pkg"; fi
    done | sort -u)"
  else
    list="$(cat "$root/tests/units.txt")"
  fi
  list="$(printf '%s\n' $list ${RUN_UNITS_EXTRA:-} | awk '!seen[$0]++')"
  for pkg in $list; do
    src="$root/$pkg/tests/${pkg}_test.sd"
    if [ -n "${RUN_UNITS_OVERLAY:-}" ] &&
       [ -f "$RUN_UNITS_OVERLAY/$pkg/tests/${pkg}_test.sd" ]; then
      src="$RUN_UNITS_OVERLAY/$pkg/tests/${pkg}_test.sd"
    fi
    bin="$TMP/$pkg"
    rm -f "$bin"
    if [ -n "$target" ]; then
      if ! "$compiler" "$src" "$bin" "$target" 2>"$TMP/$pkg.build"; then
        echo "FAIL $pkg (compile)"
        sed 's/^/  /' "$TMP/$pkg.build"
        fail=$((fail + 1))
        continue
      fi
    else
      if ! "$compiler" "$src" "$bin" 2>"$TMP/$pkg.build"; then
        echo "FAIL $pkg (compile)"
        sed 's/^/  /' "$TMP/$pkg.build"
        fail=$((fail + 1))
        continue
      fi
    fi
    if ! chmod +x "$bin"; then
      echo "FAIL $pkg (chmod)"
      fail=$((fail + 1))
      continue
    fi
    if [ "${RUN_UNITS_SIGN:-0}" = "1" ]; then
      if ! codesign --force --sign - "$bin" >/dev/null 2>&1; then
        echo "FAIL $pkg (codesign)"
        fail=$((fail + 1))
        continue
      fi
    fi
    rc=0
    if [ "$tmo" -gt 0 ]; then
      out="$(cd "$TMP" && perl -e "alarm $tmo; exec @ARGV" "./$pkg" 2>"$TMP/$pkg.run.err")" || rc=$?
    else
      out="$(cd "$TMP" && "./$pkg" 2>"$TMP/$pkg.run.err")" || rc=$?
    fi
    if [ "$rc" -ne 0 ]; then
      echo "FAIL $pkg (run rc=$rc)"
      sed 's/^/  /' "$TMP/$pkg.run.err"
      fail=$((fail + 1))
      continue
    fi
    if [ "$out" != "ok" ]; then
      echo "FAIL $pkg (output): $out"
      fail=$((fail + 1))
      continue
    fi
    echo "ok $pkg"
    pass=$((pass + 1))
  done
}
