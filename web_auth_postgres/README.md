# web_auth_postgres

PostgreSQL persistence adapter for web_auth using parameterized postgres queries.

It provides schema migration seedweb.auth version 1 through pg_migrations,
local user creation with Argon2id hashing, generic-error password authentication,
role/permission assignment, permission loading, hashed revocable sessions,
CSRF digest validation, and expired-session cleanup.

The auth server reference uses these APIs for login, logout, cookie-backed
sessions, and RBAC. Applications still own user-facing HTTP handlers and password
policy. The reference integration provides persistent per-source login throttling: five
failed attempts per 15-minute window. Behind a reverse proxy, configure its
immediate IPv4 address and ensure it overwrites X-Forwarded-For with one
canonical client IPv4 value. Forwarded headers are accepted only from that
configured peer. Session cookies must be HttpOnly and SameSite=Lax, with Secure
over HTTPS. The example does not provide account recovery or production process
supervision.

User, session, and RBAC queries use parameters. Migration SQL is trusted source
code and runs transactionally through pg_migrations. Version 1 creates
seedweb_users, seedweb_sessions, seedweb_roles, seedweb_user_roles, and
seedweb_role_permissions. Preserve these tables with forward migrations.

## Integration verification

Run tests/run-postgres-integration.sh to compile and exercise the data layer and
HTTP auth server against a disposable PostgreSQL cluster. It requires initdb,
pg_ctl, runuser, curl, and a postgres system account. The script binds the
private cluster to a dynamically selected loopback port, never connects to the
system PostgreSQL service, and removes its temporary data directory on exit.

External identity links are available through web_auth_postgres_external_identity_link and web_auth_postgres_external_identity_user. Migration version 3 creates a provider-neutral (provider_key, issuer, subject) mapping to an existing active local user. Callers must verify the external provider response and its issuer, audience, signature, nonce, and any required email-verification policy before linking or resolving the identity. Email is not an identity key. Linking is idempotent and refuses to move an identity already linked to another user. This library does not provision users or assign roles during external login.

The PostgreSQL adapter also stores OIDC login transactions: it stores the state digest, nonce, PKCE verifier, configured redirect URI, and expiry, then atomically consumes each unexpired state once. Its cleanup API removes expired transactions in bounded batches. Pair this with web_auth_oidc transaction generation and verification. The adapter does not perform provider login or create application sessions.

Account lifecycle: web_auth_postgres_user_set_active atomically changes the active status and revokes existing browser sessions. Applications must enforce the caller's admin permission, preserve a recovery administrator, and record the action in their audit trail. Reactivation does not restore prior sessions.
