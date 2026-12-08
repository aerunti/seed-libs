# web_auth_postgres_libpq

PostgreSQL persistence adapter for SeedWeb local authentication over the reusable libpq connection in `seed-libs/postgres_ffi`.

Provides versioned schema migration, Argon2id password hashing and verification, local users, revocable sessions, CSRF digests, RBAC, and persistent per-client login throttling. SQL values are parameterized; migrations use `pg_migrations_libpq`. Applications own HTTP forms, identity-to-domain mapping, and policy.

The API accepts an existing libpq `conn` handle, so it can share a connection strategy based on PostgreSQL conninfo and `.pgpass`. It returns the same generic credential failure for unknown, disabled, and incorrect-password accounts. Session tokens and CSRF values are stored as digests.

External identity links are available through web_auth_postgres_libpq_external_identity_link and web_auth_postgres_libpq_external_identity_user. Migration version 3 creates a provider-neutral (provider_key, issuer, subject) mapping to an existing active local user. Callers must verify the external provider response and its issuer, audience, signature, nonce, and any required email-verification policy before linking or resolving the identity. Email is not an identity key. Linking is idempotent and refuses to move an identity already linked to another user. This library does not provision users or assign roles during external login.

The PostgreSQL adapter also stores OIDC login transactions: it stores the state digest, nonce, PKCE verifier, configured redirect URI, and expiry, then atomically consumes each unexpired state once. Its cleanup API removes expired transactions in bounded batches. Pair this with web_auth_oidc transaction generation and verification. The adapter does not perform provider login or create application sessions.
## Framework-independent consumer example

`examples/auth_flow.sd` uses this adapter directly with `postgres_ffi` and
`time`; it does not import SeedWeb or `web_framework`. The CLI provisions a
local account, creates a role and permission, authenticates the account, stores
and looks up a revocable session, validates its CSRF token, loads RBAC grants,
and revokes the session. It never prints the raw session or CSRF token.

Compile it with the Seed compiler, then run it against a disposable database
using a fresh email address. Keep database credentials in libpq `.pgpass`; the
account password is read from stdin.

```sh
/opt/sandbox/seed-lang/.build/seedc --check examples/auth_flow.sd
/opt/sandbox/seed-lang/.build/seedc examples/auth_flow.sd /tmp/auth-library-example
chmod +x /tmp/auth-library-example
read -r -s AUTH_EXAMPLE_PASSWORD
printf '%s\n' "$AUTH_EXAMPLE_PASSWORD" | /tmp/auth-library-example "$PG_CONNINFO" auth-example@example.test
unset AUTH_EXAMPLE_PASSWORD
```



Migration version 5 adds a PostgreSQL JWKS cache keyed by the exact configured
issuer and JWKS URI. `web_auth_postgres_libpq_oidc_jwks_get` returns only unexpired
entries. Applications claim a provider refresh slot atomically before fetching
and storing keys; the cooldown limits concurrent refreshes and unknown-`kid`
refreshes across workers. The Codekeep and generated SeedWeb callbacks use a
15-minute cache lifetime and a 60-second refresh cooldown. Expired keys are not
used when refresh fails. `kid` matching is only a refresh hint; ID-token
signatures and claims still require full OIDC verification.

Account lifecycle: web_auth_postgres_libpq_user_set_active atomically changes the active status and revokes existing browser sessions. Applications must enforce the caller's admin permission, preserve a recovery administrator, and record the action in their audit trail. Reactivation does not restore prior sessions.
