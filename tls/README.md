# tls

TLS 1.3 records and client sessions over `crypto`, `x509`, `rsa` and
`ecdsa`, with a caller-owned transport. Client only: TLS 1.2, a server
and Windows are not implemented.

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
