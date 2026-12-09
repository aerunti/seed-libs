# web_auth_oidc

Reusable OpenID Connect primitives for Seed web applications. The package
fetches configured provider metadata and JWKS documents over HTTPS, verifies
compact RS256 ID tokens, and checks exact issuer, audience, nonce, subject,
azp, and bounded time claims.

It also generates short-lived state, nonce, and PKCE verifier values; builds
authorization-code URLs with S256; and exchanges authorization codes using
PKCE over HTTPS. Discovery redirects are restricted to the same origin. Token
endpoint redirects are rejected. Client authentication supports advertised
client_secret_basic, client_secret_post, and public-client methods. Client
secrets are sent only over validated HTTPS and are never added to URLs. Token
request bodies and responses can contain secrets or bearer tokens; applications
must not include them in logs.

The application still owns the durable login transaction and callback. Persist
the state hash, nonce, verifier, redirect URI, and expiry server-side. Atomically
consume the stored state before marking the working transaction consumed and
calling the code-exchange function; then verify the returned ID token before
creating a session. The consumed flag in the library value is not durable and
does not replace the application's database transaction. Store client secrets in a secret
manager. The package does not create local accounts, assign permissions, or
create application sessions.

Use a tenant-specific, administrator-configured issuer for the initial Entra
integration. Never derive the expected issuer or metadata/JWKS URL from an
unverified token claim. The provider metadata URL must be configured over
HTTPS, and the client must validate TLS roots and hostnames.

The verified identity result also exposes the optional paired tid and oid claims as tenant_id and object_id. Consumers that use them should compare tenant_id with their configured tenant before provisioning; Codekeep does so in its default Entra mode. Generic providers can key identities by exact issuer and subject instead.


The package exposes `web_auth_oidc_id_token_kid` and
`web_auth_oidc_jwks_has_kid` for cache refresh decisions. A token `kid` is an
untrusted lookup hint only: always call `web_auth_oidc_id_token_verify` before
creating a session. This package does not persist JWKS or decide cache lifetime.


## Independent consumer example

`examples/authorization_request.sd` creates a short-lived state/nonce/PKCE
transaction and builds an authorization-code URL from administrator-configured
HTTPS endpoints. It does not contact a provider or print the generated URL or
secrets. Build and run it from the package directory with:

```sh
seedc examples/authorization_request.sd /tmp/seed-web-oidc-example
chmod +x /tmp/seed-web-oidc-example
/tmp/seed-web-oidc-example
```

The example uses the Seed wall clock for its timestamp. Production applications
must persist the transaction values server-side, atomically
consume stored state before code exchange, and validate the returned ID token.

## PostgreSQL JWKS cache (absorbed package)

`src/web_auth_oidc_postgres_libpq.sd` (formerly the
`web_auth_oidc_postgres_libpq` package) provides reusable OIDC JWKS
retrieval backed by the PostgreSQL cache in `web_auth_postgres_libpq`:
`kid` hint parsing, fresh-cache lookup, atomic refresh claims, HTTPS key
retrieval, bounded storage and fail-closed expiry. A cache hit is only a
hint — always verify the ID token with
`web_auth_oidc_id_token_verify` before accepting the identity. See
`examples/jwks_cache.sd`.
