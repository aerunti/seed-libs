# jwt

Bounded compact JWS helpers for Seed applications. Supports HS256 and RS256
signature verification, base64url decoding, and conversion of RSA PEM/JWK
public keys to DER.

This package verifies signatures only. Applications must separately validate
the expected algorithm, issuer, audience, time claims, nonce, and key policy.
Do not treat decoded JWT claims as trusted before signature and claim checks.
The SeedWeb OIDC verifier builds that policy on top of this package.

RS256 public keys are expected to be at least 2048 bits in consumers. JWKS
documents must come from configured HTTPS endpoints. This package does not
fetch keys or implement an OIDC login flow.
