#!/usr/bin/env bash
set -euo pipefail
LIB_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SEEDC="${SEEDC:-/opt/sandbox/seed-lang/.build/seedc}"
PG_BIN="${PG_BIN:-/usr/lib/postgresql/18/bin}"
SEED_WEB="${SEED_WEB:-/opt/sandox/seed-apps/seed-web}"
TMP="$(mktemp -d /tmp/seedweb-pg.XXXXXX)"
case "$TMP" in /tmp/seedweb-pg.*) ;; *) echo "unsafe temporary directory" >&2; exit 2 ;; esac
AUTH_PID=""
cleanup() {
  if [[ -n "$AUTH_PID" ]]; then
    kill "$AUTH_PID" >/dev/null 2>&1 || true
    wait "$AUTH_PID" >/dev/null 2>&1 || true
  fi
  runuser -u postgres -- "$PG_BIN/pg_ctl" -D "$TMP/data" -m immediate stop >/dev/null 2>&1 || true
  case "$TMP" in
    /tmp/seedweb-pg.*) rm -rf -- "$TMP" ;;
    *) echo "refusing to remove unexpected path: $TMP" >&2 ;;
  esac
}
trap cleanup EXIT
chown postgres:postgres "$TMP"
choose_port() {
  python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()'
}
DB_PORT="$(choose_port)"
HTTP_PORT="$(choose_port)"
while [[ $HTTP_PORT == $DB_PORT ]]; do HTTP_PORT=$(choose_port); done
runuser -u postgres -- "$PG_BIN/initdb" -D "$TMP/data" -A trust --no-locale -E UTF8 >/dev/null
runuser -u postgres -- "$PG_BIN/pg_ctl" -D "$TMP/data" -o "-h 127.0.0.1 -p $DB_PORT -k $TMP" -w start >/dev/null

"$SEEDC" "$LIB_ROOT/tests/pg_integration.sd" "$TMP/pg-integration"
chmod +x "$TMP/pg-integration"
"$TMP/pg-integration" 127.0.0.1 "$DB_PORT" postgres "" postgres

"$SEEDC" "$LIB_ROOT/tests/pg_jwks_native_test.sd" "$TMP/pg-jwks-native"
chmod +x "$TMP/pg-jwks-native"
"$TMP/pg-jwks-native" 127.0.0.1 "$DB_PORT" postgres "" postgres

"$SEEDC" "$SEED_WEB/examples/auth_server/bootstrap.sd" "$TMP/auth-bootstrap"
"$SEEDC" "$SEED_WEB/examples/auth_server/main.sd" "$TMP/auth-server"
chmod +x "$TMP/auth-bootstrap" "$TMP/auth-server"
PG_CONNINFO="host=127.0.0.1 port=$DB_PORT dbname=postgres user=postgres sslmode=disable connect_timeout=3"
printf '%s\n' 'Seedweb-Test-Password-123!' |
  "$TMP/auth-bootstrap" "$PG_CONNINFO" admin@example.test Admin
"$TMP/auth-server" "$HTTP_PORT" "$PG_CONNINFO" false 127.0.0.1 "" 16384 65536 5000 30000 >"$TMP/auth-server.log" 2>&1 &
AUTH_PID=$!

BASE="http://127.0.0.1:$HTTP_PORT"
COOKIE_JAR="$TMP/cookies.txt"
for attempt in $(seq 1 300); do
  if curl --max-time 2 -sS -o /dev/null "$BASE/"; then break; fi
  sleep 0.1
done
kill -0 "$AUTH_PID"
LIVE_CODE="$(curl --max-time 5 -sS -o "$TMP/live.json" -w '%{http_code}' "$BASE/health/live")"
[[ "$LIVE_CODE" == 200 ]]
grep -q '"status":"live"' "$TMP/live.json"
LIVE_TYPE="$(curl --max-time 5 -sS -o /dev/null -w '%{content_type}' "$BASE/health/live")"
[[ "$LIVE_TYPE" == 'application/json; charset=utf-8' ]]
READY_CODE="$(curl --max-time 5 -sS -o "$TMP/ready.json" -w '%{http_code}' "$BASE/health/ready")"
[[ "$READY_CODE" == 200 ]]
grep -q '"status":"ready"' "$TMP/ready.json"
LOGIN_CODE="$(curl --max-time 5 -sS -c "$COOKIE_JAR" -o "$TMP/login.html" -w '%{http_code}' "$BASE/login")"
[[ "$LOGIN_CODE" == 200 ]]
LOGIN_CSRF="$(grep -oE "name=csrf value='[0-9a-f]{64}'" "$TMP/login.html" | sed -E "s/.*value='([0-9a-f]{64})'.*/\1/")"
[[ ${#LOGIN_CSRF} == 64 ]]
NO_PROXY_CODE="$(curl --max-time 5 -sS -b "$COOKIE_JAR" -o /dev/null -w '%{http_code}' \
  --data-urlencode "csrf=$LOGIN_CSRF" --data-urlencode 'email=admin@example.test' \
  --data-urlencode 'password=Seedweb-Test-Password-123!' "$BASE/login")"
[[ "$NO_PROXY_CODE" == 503 ]]
LOGIN_CODE="$(curl --max-time 5 -sS -L -b "$COOKIE_JAR" -c "$COOKIE_JAR" -o "$TMP/signed-in.html" -w '%{http_code}' \
  -H 'X-Forwarded-For: 198.51.100.8' \
  --data-urlencode "csrf=$LOGIN_CSRF" --data-urlencode 'email=admin@example.test' \
  --data-urlencode 'password=Seedweb-Test-Password-123!' "$BASE/login")"
[[ "$LOGIN_CODE" == 200 ]]
grep -q 'SeedWeb' "$TMP/signed-in.html"

DEMANDS_CODE="$(curl --max-time 5 -sS -b "$COOKIE_JAR" -o "$TMP/demands.html" -w '%{http_code}' "$BASE/demandas")"
[[ "$DEMANDS_CODE" == 200 ]]
grep -q 'name=title' "$TMP/demands.html"

CSRF_CODE="$(curl --max-time 5 -sS -b "$COOKIE_JAR" -o /dev/null -w '%{http_code}' -d '' "$BASE/logout")"
[[ "$CSRF_CODE" == 403 ]]
LOGOUT_CSRF="$(grep -oE 'name=csrf value=[0-9a-f]{64}' "$TMP/signed-in.html" | head -n 1 | sed 's/.*value=//')"
LOGOUT_CODE="$(curl --max-time 5 -sS -b "$COOKIE_JAR" -c "$COOKIE_JAR" -o "$TMP/logout.html" -w '%{http_code}' \
  --data-urlencode "csrf=$LOGOUT_CSRF" "$BASE/logout")"
[[ "$LOGOUT_CODE" == 200 ]]
AFTER_LOGOUT="$(curl --max-time 5 -sS -b "$COOKIE_JAR" -o /dev/null -w '%{http_code}' "$BASE/demandas")"
[[ "$AFTER_LOGOUT" == 401 ]]

LOGIN_CODE="$(curl --max-time 5 -sS -b "$COOKIE_JAR" -c "$COOKIE_JAR" -o "$TMP/login-again.html" -w '%{http_code}' "$BASE/login")"
[[ "$LOGIN_CODE" == 200 ]]
LOGIN_CSRF="$(grep -oE "name=csrf value='[0-9a-f]{64}'" "$TMP/login-again.html" | sed -E "s/.*value='([0-9a-f]{64})'.*/\1/")"
[[ ${#LOGIN_CSRF} == 64 ]]
for attempt in $(seq 1 5); do
  FAILED_CODE="$(curl --max-time 5 -sS -b "$COOKIE_JAR" -c "$COOKIE_JAR" -o "$TMP/failed-login.html" -w '%{http_code}' \
    -H 'X-Forwarded-For: 198.51.100.8' \
    --data-urlencode "csrf=$LOGIN_CSRF" --data-urlencode 'email=admin@example.test' \
    --data-urlencode 'password=wrong-password' "$BASE/login")"
  if [[ "$FAILED_CODE" != 401 ]]; then
    cat "$TMP/auth-server.log" >&2
    cat "$TMP/failed-login.html" >&2
    exit 1
  fi
  [[ "$FAILED_CODE" == 401 ]]
done
LIMIT_CODE="$(curl --max-time 5 -sS -b "$COOKIE_JAR" -o /dev/null -w '%{http_code}' \
  -H 'X-Forwarded-For: 198.51.100.8' \
  --data-urlencode "csrf=$LOGIN_CSRF" --data-urlencode 'email=admin@example.test' \
  --data-urlencode 'password=Seedweb-Test-Password-123!' "$BASE/login")"
[[ "$LIMIT_CODE" == 429 ]]
# Simulate a database outage by stopping the server: the auth server
# opens a fresh libpq connection per request, so terminating existing
# backends would not make readiness fail (new connections still work).
runuser -u postgres -- "$PG_BIN/pg_ctl" -D "$TMP/data" -m fast -w stop >/dev/null
READY_DOWN_CODE="$(curl --max-time 5 -sS -o "$TMP/ready-down.json" -w '%{http_code}' "$BASE/health/ready")"
[[ "$READY_DOWN_CODE" == 503 ]]
grep -q '"status":"unavailable"' "$TMP/ready-down.json"
LIVE_DOWN_CODE="$(curl --max-time 5 -sS -o "$TMP/live-down.json" -w '%{http_code}' "$BASE/health/live")"
[[ "$LIVE_DOWN_CODE" == 200 ]]
grep -q '"status":"live"' "$TMP/live-down.json"

echo "HTTP/PostgreSQL integration passed"
