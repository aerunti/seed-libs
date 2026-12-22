# web_auth

Optional local-authentication helpers for Seed web applications. The package
builds on `seed-libs/password`, `seed-libs/crypto` and `seed-libs/text`.

- Hash/verify local passwords with the bounded Argon2id profile.
- Generate 256-bit opaque session and CSRF tokens using kernel `getrandom` randomness.
- Store only SHA-256 token digests; compare token digests in constant time.
- Extract exactly one Bearer token from a parsed HTTP header block; duplicate
  `Authorization` headers and malformed opaque credentials fail closed.
- Build bounded `HttpOnly; SameSite=Lax` session cookies and logout cookies.

The package does not implement a database or session lookup. Applications must
persist `(token_digest, user_id, expires_at, revoked_at)` in a server-side store,
never persist raw session tokens, enforce authentication rate limits, and pass
permissions from the authenticated identity to `web_framework` route checks.
Set the cookie `Secure` flag for HTTPS deployments. CSRF tokens must be bound
to the server-side session and checked on state-changing requests; this package
only generates their random value.

No system cryptography library is required: the password package uses pure-Seed
Argon2id and `getrandom`. See the password package for its profile and
password-storage tradeoffs.


## Independent consumer example

`examples/local_auth_tokens.sd` demonstrates opaque token generation, storing
and checking a digest, secure cookie construction, strict cookie and Bearer
header parsing, and a CSRF token digest. It never prints credentials. Build and
run it from the package directory with:

```sh
seedc examples/local_auth_tokens.sd /tmp/seed-web-auth-example
chmod +x /tmp/seed-web-auth-example
/tmp/seed-web-auth-example
```

The example exercises token helpers only. A real application must persist
session digests server-side, bind the CSRF digest to the session, and validate
it on every state-changing request.

## PostgreSQL adapters (absorbed packages)

This package also contains the PostgreSQL persistence adapters that used to
live in the `web_auth_postgres` and `web_auth_postgres_libpq` packages:

- `src/web_auth_postgres.sd` — adapter over the native `postgres` client:
  schema migration `seedweb.auth` version 1 through `pg_migrations`, local
  user creation with Argon2id hashing, generic-error password authentication,
  role/permission assignment, permission loading, hashed revocable sessions,
  CSRF digest validation, expired-session cleanup, external identity links
  (migration v3), OIDC login-transaction storage and account lifecycle.
- `src/web_auth_postgres_libpq.sd` — the same adapter over a libpq
  connection handle (`postgres_ffi`, migrations via `pg_migrations_libpq`).

User, session and RBAC values are parameterized; migration SQL is trusted
source code and runs transactionally. Session cookies must be HttpOnly and
SameSite=Lax, with Secure over HTTPS. See `examples/auth_flow.sd` for a
framework-independent libpq consumer and `tests/run-postgres-integration.sd`
for the disposable-cluster integration harness (requires initdb, pg_ctl,
runuser, curl and a postgres system account).
