#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SEEDC="${1:?usage: http_dup_failure.sh /path/to/seedc}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

"$SEEDC" "$ROOT/http/tests/http_dup_failure_test.sd" \
  "$TMP/http_dup_failure" >/dev/null
chmod +x "$TMP/http_dup_failure"
python3 - "$TMP/http_dup_failure" <<'PY'
import resource, subprocess, sys

program = sys.argv[1]
for limit in (5, 6):
    def limit_fds(value=limit):
        resource.setrlimit(resource.RLIMIT_NOFILE, (value, value))

    result = subprocess.run([program], stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True, timeout=5,
                            preexec_fn=limit_fds)
    if result.returncode != 0 or result.stdout.strip() != "ok":
        raise RuntimeError("listener duplication failure at fd limit %d was "
                           "not cleaned up: %r %r (status %d)" %
                           (limit, result.stdout, result.stderr,
                            result.returncode))
print("http-dup-failure: EMFILE on either duplicate is cleaned up without hanging")
PY
