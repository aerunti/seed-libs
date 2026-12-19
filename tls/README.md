# tls

TLS 1.3/1.2 records and client sessions plus a TLS 1.3/1.2 server (ECDSA
P-256 or RSA leaf) over `crypto`, `x509`, `rsa` and `ecdsa`, with a
caller-owned transport. The client also accepts a DANE anchor bundle built by
`tls_dane_anchor` (DANE-EE/PKIX-EE/DANE-TA over cert/SPKI and exact/SHA-256/
SHA-512 matching), and `x509` exposes the SPKI byte range for selector 1.
TLS 1.2 server compatibility uses
ECDHE-ECDSA-AES-256-GCM-SHA384 (0xC02C) or
ECDHE-RSA-AES-256-GCM-SHA384 (0xC030) with x25519/P-256 ephemeral keys
and ALPN, plus the legacy CBC suites (0xC024/0xC028) covered by
`tests/tls_cbc_test.sd`; session tickets and Windows remain open.
A 2048-bit RSA server key completes TLS 1.3 with rsa_pss_rsae_sha256
(rsaEncryption leaf) or rsa_pss_pss_sha256 (id-RSASSA-PSS leaf) using
RFC 8017 PSS signing from `rsa_sign_pss_sha256`, on both the TCP server
path and the QUIC message pump; the matching TLS 1.2 signatures use
rsa_pkcs1_sha256 or rsa_pss_pss_sha256. The loopback suite
`tests/tls_rsa_test.sd` drives the QUIC pump and a spawned TCP
`tls_server_handshake` with both an rsaEncryption and an id-RSASSA-PSS
cert/key pair. Server-side
1.2 is exercised through `seed-apps/seed-mail/tests/integration_web_tls.sd`
with curl frozen at TLS 1.2 for both ECDSA and RSA 2048 leaves (HTTP/1.1
and h2).

Status: **experimental**. This package is a pure-Seed implementation
maintained for portability and for the interop tests in `tests/`
(OpenSSL server as the oracle).

The other TLS path in this repository is `http/src/http_tls.sd`, which
binds OpenSSL 3 through FFI. It is also experimental. By decision
(2026-12-09) neither path is designated the supported one; pick per
consumer constraints, and do not treat either as production TLS yet.
`crypto`'s portable AES is table-driven and not constant-time (see the
`shortcut:` note in `crypto/src/crypto.sd`), so this package fails closed:
without AES-NI (`crypto_aesni_available()` is false) `install_raw` refuses
to build secret session keys instead of falling back to the table path.
That makes pure-Seed TLS an x86-64-with-AES-NI path today; everywhere else
use `http/src/http_tls.sd` (OpenSSL 3).
