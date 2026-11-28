# Installed HTTPS client and server

This project exercises the optional `http_tls.sd` module through Seed's
installed project workflow. It has two modes:

- `serve PORT CERT KEY` starts a one-request HTTPS server on IPv4 loopback.
- `serve6 PORT CERT KEY` starts the same server on IPv6 loopback (`::1`).
- `get URL CA_FILE` performs a verified HTTPS GET and prints the response body.

The TLS module requires Linux, the glibc loader, and OpenSSL 3 (`libssl.so.3`).
The client always validates the certificate chain and hostname; `CA_FILE` adds
trust for a private CA. The server uses a PEM certificate chain and key.

For a local consumer run, place the `http` and `net` source packages under
`src/http` and `src/net`, then use the installed tool:

```sh
seed pkg resolve
seed pkg install
seed check
seed build
seed run -- serve 8443 server.pem server.key
```

In another terminal, request the route with the CA that issued the certificate:

```sh
seed run -- get https://localhost:8443/health ca.pem
```

Use `serve6` and `https://[::1]:PORT/health` to exercise the IPv6 loopback path.

The integration harness creates a temporary project, stages those local source
packages, installs the toolchain, generates a local CA and server certificate,
and exercises both client/server paths end to end when IPv6 loopback is enabled:

```sh
bash ../../http/tests/https_installed_consumer.sh /path/to/installed/seed
```
