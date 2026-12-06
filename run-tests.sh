#!/usr/bin/env bash
# Build the seed-lang compiler and run every seed-libs test.
# Tests are compiled directly (not through the artifact cache) to keep the test
# run independent of any cached entry; the cache key itself does cover the
# transitive import closure (pinned by seed-lang tests/seedbuild.sh step 5b).
# Windows uses the PowerShell twin, run-tests.ps1; this script is Linux/macOS.
set -u
set -o pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
CORE="${SEED_LANG:-$ROOT/../seed-lang}"

if [ ! -d "$CORE" ]; then
  echo "seed-libs: missing sibling $CORE" >&2
  exit 1
fi
if ! TMP="$(mktemp -d)"; then
  echo "seed-libs: failed to create a temporary directory" >&2
  exit 1
fi
trap 'if [ "${KEEP_SEEDLIB_TMP:-0}" = 1 ]; then echo "seed-libs: preserved $TMP"; else rm -rf "$TMP"; fi' EXIT

echo "seed-libs: building seedc from $CORE"
if ! "$CORE/bootstrap/seed0" "$CORE/tools/seed/seedbuild.sd" -- build \
     "$CORE/compiler/seedc.sd" --out "$TMP/seedc" --cache "$TMP/cache" \
     >"$TMP/build.out" 2>"$TMP/build.err"; then
  echo "seed-libs: compiler build failed" >&2
  cat "$TMP/build.err" >&2
  exit 1
fi
chmod +x "$TMP/seedc"

# Exercise the same libraries through the installed project workflow. Vendor
# the three declared local dependencies under src/ so source imports and
# seed.toml dependency paths resolve inside the project boundary.
echo "seed-libs: installed project consumer — sortfield (text + cli + fs)"
if ! [ -x "$CORE/bootstrap/seed0" ]; then
  make -C "$CORE/bootstrap" seed0 >/dev/null 2>&1 || { echo "seed-libs: seed0 build failed" >&2; exit 1; }
fi
if ! "$CORE/bootstrap/seed0" "$CORE/tools/seed/seed_install.sd" -- "$TMP/prefix" --cache "$TMP/cache" \
     >"$TMP/install.out" 2>"$TMP/install.err"; then
  echo "FAIL installed toolchain (install)"
  cat "$TMP/install.err" >&2
  exit 1
fi
PROJECT="$TMP/sortfield-project"
if ! "$TMP/prefix/bin/seed" new sortfield_app "$PROJECT" >"$TMP/new.out" 2>"$TMP/new.err"; then
  echo "FAIL installed seed new"
  cat "$TMP/new.out" "$TMP/new.err" >&2
  exit 1
fi
cp -R "$ROOT/cli" "$PROJECT/src/cli"
cp -R "$ROOT/fs" "$PROJECT/src/fs"
cp -R "$ROOT/text" "$PROJECT/src/text"
cp "$ROOT/sortfield.sd" "$PROJECT/src/main.sd"
cat > "$PROJECT/seed.toml" <<'EOF'
[package]
name = "sortfield_app"
version = "0.1.0"

[dependencies]
cli = "src/cli"
fs = "src/fs"
text = "src/text"
EOF
cat > "$PROJECT/tests/smoke.sd" <<'EOF'
fn main() { print("installed library consumer ok"); }
EOF
printf 'b 2\na 9\nc 1\n' > "$PROJECT/input.txt"
export SEED_STORE="$TMP/project-store"
export XDG_CACHE_HOME="$TMP/project-cache"
SEED="$TMP/prefix/bin/seed"
if ! (cd "$PROJECT" && "$SEED" pkg resolve && "$SEED" pkg install &&
      "$SEED" pkg verify && "$SEED" check && "$SEED" build && "$SEED" test) \
      >"$TMP/project.out" 2>"$TMP/project.err"; then
  echo "FAIL installed sortfield project workflow"
  cat "$TMP/project.out" "$TMP/project.err" >&2
  exit 1
fi
if ! sf_project_out="$(cd "$PROJECT" && "$SEED" run -- --field 1 input.txt 2>"$TMP/project.run.err")"; then
  echo "FAIL installed sortfield run"
  cat "$TMP/project.run.err" >&2
  exit 1
fi
if [ "$sf_project_out" != "$(printf 'c 1\nb 2\na 9')" ]; then
  echo "FAIL installed sortfield output: [$sf_project_out]"
  cat "$TMP/project.run.err" >&2
  exit 1
fi
if [ ! -x "$PROJECT/build/sortfield_app" ]; then
  echo "FAIL installed sortfield did not publish its project executable" >&2
  exit 1
fi
echo "ok installed sortfield project (new/resolve/install/verify/check/build/test/run)"
unset SEED_STORE XDG_CACHE_HOME

pass=1
fail=0
# The package loop is shared with the macOS arm64 gate: the list lives in
# tests/units.txt and the driver in tests/lib/units.sh.
. "$ROOT/tests/lib/units.sh"
run_units "$ROOT" "$TMP/seedc" "" 0

echo "seed-libs: DNS wire protocol integration"
if bash "$ROOT/net/tests/net_dns_wire.sh" "$TMP/seedc"; then
  pass=$((pass + 1))
else
  echo "FAIL DNS wire protocol integration"
  fail=$((fail + 1))
fi

echo "seed-libs: portable local hostname resolution"
if bash "$ROOT/net/tests/net_hostname.sh" "$TMP/seedc"; then
  pass=$((pass + 1))
else
  echo "FAIL portable local hostname resolution"
  fail=$((fail + 1))
fi

if command -v python3 >/dev/null; then
  echo "seed-libs: bounded HTTP route server"
  if bash "$ROOT/http/tests/http_route_server.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL bounded HTTP route server"
    fail=$((fail + 1))
  fi
  if command -v unshare >/dev/null && \
     unshare --user --map-root-user --net --mount --fork /bin/true \
       >/dev/null 2>&1; then
    echo "seed-libs: IPv6-only installed HTTP consumer"
    if bash "$ROOT/http/tests/http_ipv6_only_consumer.sh" "$TMP/seedc"; then
      pass=$((pass + 1))
    else
      echo "FAIL IPv6-only installed HTTP consumer"
      fail=$((fail + 1))
    fi
  else
    echo "skip IPv6-only HTTP consumer (rootless network namespace unavailable)"
  fi
  echo "seed-libs: controlled HTTP shutdown"
  if bash "$ROOT/http/tests/http_shutdown.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL controlled HTTP shutdown"
    fail=$((fail + 1))
  fi
  echo "seed-libs: HTTP SIGTERM shutdown"
  if bash "$ROOT/http/tests/http_signal_shutdown.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL HTTP SIGTERM shutdown"
    fail=$((fail + 1))
  fi
  echo "seed-libs: HTTP SIGINT shutdown"
  if bash "$ROOT/http/tests/http_signal_shutdown.sh" "$TMP/seedc" SIGINT; then
    pass=$((pass + 1))
  else
    echo "FAIL HTTP SIGINT shutdown"
    fail=$((fail + 1))
  fi
  echo "seed-libs: HTTP accept failure cleanup"
  if bash "$ROOT/http/tests/http_accept_failure.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL HTTP accept failure cleanup"
    fail=$((fail + 1))
  fi
  echo "seed-libs: HTTP listener duplication failure"
  if bash "$ROOT/http/tests/http_dup_failure.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL HTTP listener duplication failure"
    fail=$((fail + 1))
  fi
  echo "seed-libs: HTTP total write deadline"
  if bash "$ROOT/http/tests/http_write_deadline.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL HTTP total write deadline"
    fail=$((fail + 1))
  fi
  echo "seed-libs: static HTTP root confinement"
  if bash "$ROOT/http/tests/http_static_security.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL static HTTP root confinement"
    fail=$((fail + 1))
  fi
else
  echo "skip static HTTP security integration (python3 is optional test dependency)"
fi

# Chunked/streaming writer and >10 MiB response reader; no TLS dependency.
echo "seed-libs: HTTP chunked streaming"
if bash "$ROOT/http/tests/http_stream.sh" "$TMP/seedc"; then
  pass=$((pass + 1))
else
  echo "FAIL HTTP chunked streaming"
  fail=$((fail + 1))
fi

# HTTPS is an optional OpenSSL 3 integration. Exercise verified TLS whenever
# the host provides the matching runtime and certificate tooling.
if command -v openssl >/dev/null && command -v python3 >/dev/null &&
   openssl version 2>/dev/null | grep -q '^OpenSSL 3\.'; then
  echo "seed-libs: HTTPS client — OpenSSL 3"
  if bash "$ROOT/http/tests/http_tls.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    fail=$((fail + 1))
  fi
  echo "seed-libs: controlled HTTPS shutdown"
  if bash "$ROOT/http/tests/https_shutdown.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL controlled HTTPS shutdown"
    fail=$((fail + 1))
  fi
  echo "seed-libs: HTTPS accept and listener duplication failures"
  if bash "$ROOT/http/tests/https_supervisor_failure.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL HTTPS accept and listener duplication failures"
    fail=$((fail + 1))
  fi
  echo "seed-libs: HTTPS SIGTERM shutdown"
  if bash "$ROOT/http/tests/https_signal_shutdown.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL HTTPS SIGTERM shutdown"
    fail=$((fail + 1))
  fi
  echo "seed-libs: HTTPS total write deadline"
  if bash "$ROOT/http/tests/https_write_deadline.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL HTTPS total write deadline"
    fail=$((fail + 1))
  fi
  echo "seed-libs: installed HTTPS consumer — client + server"
  if bash "$ROOT/http/tests/https_installed_consumer.sh" "$TMP/prefix/bin/seed"; then
    pass=$((pass + 1))
  else
    echo "FAIL installed HTTPS consumer"
    fail=$((fail + 1))
  fi
  # The native TLS client is only proven against somebody else's server, so it gets
  # its own interop gate rather than being covered by the http tests, which reach for
  # OpenSSL's library instead of this one.
  echo "seed-libs: native TLS 1.3 and 1.2 interop — OpenSSL server"
  if bash "$ROOT/tls/tests/tls_interop.sh" "$TMP/seedc"; then
    pass=$((pass + 1))
  else
    echo "FAIL native TLS interop"
    fail=$((fail + 1))
  fi
else
  echo "skip HTTPS integration (OpenSSL 3 and python3 are optional test dependencies)"
fi

# The N7a CLI consumer, built twice through seedbuild: the first build must be a
# miss and the second a hit. It is also exercised through installed `seed`
# above, with local path dependencies and forwarded argv.
echo "seed-libs: packaging path — sortfield through seedbuild"
sf_first="$("$CORE/bootstrap/seed0" "$CORE/tools/seed/seedbuild.sd" -- build \
             "$ROOT/sortfield.sd" --out "$TMP/sf_pkg" --cache "$TMP/cache" 2>&1)"
case "$sf_first" in
  *"miss"*) pass=$((pass + 1)) ;;
  *) echo "FAIL sortfield packaging: first build was not a miss: $sf_first"
     fail=$((fail + 1)) ;;
esac
sf_second="$("$CORE/bootstrap/seed0" "$CORE/tools/seed/seedbuild.sd" -- build \
              "$ROOT/sortfield.sd" --out "$TMP/sf_pkg" --cache "$TMP/cache" 2>&1)"
case "$sf_second" in
  *"hit"*) pass=$((pass + 1)) ;;
  *) echo "FAIL sortfield packaging: second build was not a hit: $sf_second"
     fail=$((fail + 1)) ;;
esac

# The N7a CLI consumer: build it once and check its behaviour at the shell
# level, because exit codes and argv handling are what a tool promises.
echo "seed-libs: building sortfield (the file/text tool)"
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

echo "seed-libs: pass=$pass fail=$fail"
[ "$fail" -eq 0 ] || exit 1
