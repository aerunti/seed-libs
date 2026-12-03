# Roadmap: post-quantum TLS in Seed

## Objective and operating constraints

Implement an experimental, pure-Seed TLS 1.3 client supporting the standardized
hybrid key exchange `X25519MLKEM768`, in `seed-libs`. Do not modify the Seed
language or compiler; reusable libraries may be added. Debian Linux on SSH host
`evolua` is the primary implementation and test target. Windows and macOS ports
follow after the Linux milestone. Preserve existing classical TLS behavior and
make the negotiated group and fallback policy visible to callers.

The first milestone protects the TLS key exchange; server authentication may
continue to use the existing RSA/ECDSA certificate verification. ML-DSA,
post-quantum certificates and a TLS server are later work. Do not claim
production readiness or constant-time behavior without appropriate evidence and
independent cryptographic review.

## Starting point (2 December 2026)

The local `seed-libs` checkout was at commit `2187fe9` when inspected. Its
`tls/src/tls.sd` describes a pure-Seed TLS 1.3 and 1.2 client, using X25519 and
AES-256-GCM-SHA384. It has fixed-size handshake state and entropy buffers and
currently rejects HelloRetryRequest. The local README's TLS 1.2 statement is
stale relative to the source header; verify actual behavior before changing it.
Existing TLS interoperability tests use an OpenSSL server on Linux. The local
checkout is a separate Git repository with remotes `evolua` and `github`.

SSH to `evolua` was blocked in the prior ChatGPT Work environment before
authentication. No post-quantum implementation or tests were completed there.
This roadmap is the only change from that session. Check the remote checkout and
working tree independently; it may differ from the local snapshot. Locate the
active checkout under `/opt/sandbox` and inspect its instructions and remotes
before editing. Do not reset or overwrite existing changes.

## Normative references

- NIST FIPS 202: SHA-3 and SHAKE.
- NIST FIPS 203: ML-KEM, including published errata and validation vectors.
- RFC 10024: X25519MLKEM768 hybrid key agreement for TLS 1.3.
- RFC 9954 and the applicable TLS 1.3 specification: hybrid key exchange and
  handshake behavior. Use the final ML-KEM format, not legacy Kyber drafts.

## Execution gates

1. **Inventory and baseline.** Inspect current compiler semantics for integer
   width, shifts and overflow; byte buffers and allocation; entropy sources;
   secret lifetime/clearing; TLS record and handshake limits; and Linux test
   tools. Run relevant existing baseline tests. Record exact versions and any
   blockers. Do not assume current buffers or Windows-only findings apply.
2. **SHA-3 and SHAKE.** Implement Keccak-f[1600], SHA3-256, SHA3-512, SHAKE128
   and SHAKE256 in a reusable Seed library. Validate against independent FIPS
   vectors, including empty input, rate-boundary and multiblock input and output.
3. **ML-KEM-768.** Implement key generation, encapsulation and decapsulation
   according to FIPS 203, including key validation, implicit rejection and
   entropy requirements. Check official known-answer/ACVP vectors where
   available, malformed inputs and differential results against an independent
   implementation. Define ownership and cleanup of secret buffers.
4. **TLS 1.3 hybrid.** Implement `X25519MLKEM768` ClientHello, ServerHello,
   input lengths, secret combination in the exact RFC order, X25519 all-zero
   rejection, handshake state and bounded fragmentation. Integrate the existing
   certificate checks and record layer. Establish an authenticated connection
   and exchange application data with an independent compatible server.
5. **Policy and interoperability.** Expose the negotiated group; provide explicit
   hybrid-required and classical-allowed policies. Prove that required mode
   rejects classical negotiation, while permitted fallback is visible. Handle
   HelloRetryRequest to the scope needed for documented interoperability;
   test valid and invalid retries, malformed messages, downgrade attempts,
   entropy failure, fragmentation and invalid certificates.
6. **Hardening and documentation.** Run meaningful regression, differential,
   negative, boundary and interoperability tests on Debian; document exact
   commands, target versions, supported scope and known limitations. Review
   secret-dependent branches and memory accesses, inspect generated code where
   practical, and document what has and has not been demonstrated. Independent
   review and side-channel assessment are separate release gates.

## Suggested continuation

From PowerShell or Windows Terminal, confirm `ssh evolua` works, locate the
checkout, then read this roadmap and the repository's `AGENTS.md` and test
instructions. Start with gate 1 and continue through the gates in order. Keep
implementation and tests in the Linux checkout; preserve the no-compiler-change
constraint. Record failures and concrete blockers rather than substituting an
OpenSSL-backed implementation for pure Seed.

The roadmap is a plan, not a claim that any gate has passed. The previous
26–71 hour estimate was preliminary and should be recalibrated after the
inventory and the first independently verified SHA-3 implementation.
