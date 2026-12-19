# sasl

SASL helpers in Seed: PLAIN (RFC 4616), LOGIN helpers and SCRAM-SHA-256
(RFC 5802 / RFC 7677) client/server state helpers over `crypto`
(HMAC-SHA256, SHA-256, PBKDF2-HMAC-SHA256), plus strict base64/bytes
decoding and nonce generation. Server verification accepts the stored
PBKDF2 salt/iterations/SaltedPassword tuple and returns the server-final
`v=` signature; channel binding `-PLUS` is intentionally not implemented.

Tests: `tests/sasl_test.sd` (Seed), including the RFC 7677 section 3
SCRAM-SHA-256 vector, wrong-proof/channel-binding rejection and malformed
input checks. See `seed-apps/seed-mail` and `docs/SPECS.md` there for the
product contract.
