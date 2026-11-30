# Security policy

Seed is alpha software. Only the `main` branch is supported with security
fixes; older commits and experiment branches are not.

## Reporting a vulnerability

Do **not** open a public issue. Use GitHub's private vulnerability reporting
for this repository ("Security" tab -> "Report a vulnerability"). If that is
unavailable, contact the maintainers privately through the repository before
disclosing details.

Include:

- a description of the issue and its impact;
- the affected commit or version;
- the host, target, `seed-lang` commit and runtime;
- a minimal reproduction or test;
- whether the issue is already public.

## Scope

Especially relevant:

- TLS record, certificate, hostname or signature verification defects;
- HTTP request/response parsing, request smuggling, response splitting or
  header injection;
- path traversal or document-root confinement in `fs`, `http` or `web`;
- integer, length or bounds errors in `asn1`, `bignum`, `rsa`, `ecdsa`, `x509`,
  `crypto` or `tls`;
- SSRF policy bypass in `guard`;
- memory-safety or ownership defects in a package or its adapters;
- denial of service in a server, parser or bounded pool.

The README documents the current limits (no signing, no chain building, no
constant-time claims, client-only TLS, and the Windows opt-in gaps). A known
limitation is not a vulnerability by itself, but a bypass of a documented check
is.

## Response

Maintainers will acknowledge a report, confirm the impact, prepare a fix and
coordinate disclosure. Please give the project reasonable time before publishing
details. Credit is given if the reporter wants it.
