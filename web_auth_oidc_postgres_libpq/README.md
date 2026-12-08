# web_auth_oidc_postgres_libpq

Reusable OIDC JWKS retrieval backed by the PostgreSQL cache in
`web_auth_postgres_libpq`. This package owns `kid` hint parsing, fresh-cache
lookup, atomic refresh claims, HTTPS key retrieval, bounded storage, and
fail-closed expiry. It is framework independent.

Call `web_auth_oidc_postgres_libpq_jwks_cached(conn, provider, token, now,
ttl_seconds, cooldown_seconds, ref jwks_json)`. It returns `1` when a JWKS
value is available, `0` when cache/provider access is unavailable, and `-1`
when the untrusted JWT signing header is malformed or unsupported. Suggested
starting values are a 900-second TTL and a 60-second refresh cooldown. The
library bounds TTL to 60–86400 seconds and cooldown to 30–600 seconds.

A cache hit and `kid` match are only lookup hints. The application must still
call `web_auth_oidc_id_token_verify` with the configured issuer, client ID,
nonce, current time, and returned JWKS before accepting the identity. Expired
entries are never used after a failed provider refresh. On a refresh cooldown,
a fresh cached JWKS may still be returned; full signature verification decides
whether the presented key is acceptable.


## Standalone consumer example

`examples/jwks_cache.sd` uses the package directly with `postgres_ffi` and `time`;
it does not import SeedWeb or `web_framework`. It reads the ID token from stdin,
uses PostgreSQL `.pgpass`, applies the reusable auth/cache migrations, and prints
only whether a JWKS document is available. The program intentionally does not
authenticate the token.

```sh
/opt/sandbox/seed-lang/.build/seedc --check examples/jwks_cache.sd
/opt/sandbox/seed-lang/.build/seedc examples/jwks_cache.sd /tmp/jwks-cache-example
chmod +x /tmp/jwks-cache-example
read -r -s OIDC_ID_TOKEN
printf '%s\n' "$OIDC_ID_TOKEN" | /tmp/jwks-cache-example "$PG_CONNINFO" "$OIDC_ISSUER" "$OIDC_JWKS_URI"
unset OIDC_ID_TOKEN
```
