# seed-libs

Ordinary Seed libraries for the current `seed-lang` subset. They exist to be a
**consumer** of the resource and error surfaces: if a library cannot be written
without a language feature, that feature is the next compiler slice.

- Language and compiler: <https://github.com/aerunti/seed-lang>
- Website: <https://seed-lang.com>
- Libraries guide: <https://seed-lang.com/libs/>
- Releases: <https://github.com/aerunti/seed-libs/releases>

Some API shapes were inspired by the operational Seed tree in `seed-a`; it is
not a build or runtime dependency, and its roadmaps are only a source of ideas.
The source here targets the smaller `seed-lang` subset: free functions,
structs, enums, `List`/`Map[string,int]`/`Buf`/`bytes`, `file`,
`Result`/`Option`, `match` and `?`.

Target names (AES-NI, CLMUL, `net_*`, `disk_*`) are not language surface. They
are listed in `../seed-lang/spec/target-abi.txt`; `make surface-audit` in
`seed-lang` reports which library consumes each one. This tree must not add a
name to the language budget.

See [CONTRIBUTING.md](CONTRIBUTING.md) for scope, package layout, platform
tests and pull-request rules, plus the
[code of conduct](CODE_OF_CONDUCT.md) and [security policy](SECURITY.md).

## Platform contract

The compiler and the target ABI live in `../seed-lang`. This tree is the
portability layer: it consumes the target names the compiler exposes and hides
OS differences behind packages. It must not add language or target names of its
own.

The canonical target matrix, CI topology and port order are in
[`seed-lang/docs/PLATFORMS.md`](https://github.com/aerunti/seed-lang/blob/main/docs/PLATFORMS.md). Today the
library suite is validated on **Linux x86-64**; Windows is a **supported subset
(beta)** at the compiler/runtime level with partial adapters documented in
`../seed-lang/docs/WINDOWS_SUPPORT.md`, not full library parity. **macOS arm64**
runs the package unit tests below natively through the Mach-O backend
(`make macos-arm64-libs` in `../seed-lang`), including an OpenSSL 3 HTTPS
client handshake and the `io` event loop through `io_macos.sd`. iOS and
Android are not validated.

A package is portable only when its tests pass on the target, not when it
compiles. In particular, `io`, `sync`, `channel`, `task`, `http` and `tls` carry
Linux-specific event-loop, futex, `openat2`, `signalfd` or `libssl.so.3` paths
and need real backends before a new platform can claim library support.

The TUI stack (`pty`, `tui_input`, `tui_surface`, `tui_core`, `tui_test`,
`vtbuf`) cross-compiles for Linux x86-64, macOS arm64/x86-64 and Windows
x86-64. Its only executed end-to-end gate so far is the Linux PTY smoke in
`../seed-apps/nib/tests/pty_test.sd`; macOS and Windows still need
native PTY/ConPTY runs before claiming runtime parity. See `roadmap_tui.md`.

## Layout

```
seed-libs/
  text/src/text.sd     string helpers (lines, trim, join, split, parse int, b64, hex)
  pty/src/pty.sd       full-screen terminal session over a per-target backend
  tui_input/src/tui_input.sd  incremental keyboard and resize event parser
  tui_surface/src/tui_surface.sd  cell grid, styles and ANSI diff rendering
  tui_layout/src/tui_layout.sd  rects, constraints, viewport and focus chain
  tui_widgets/src/tui_widgets.sd  status bar, list and help overlay widgets
  tui_core/src/tui_core.sd  session lifecycle, event source and frame sink
  tui_test/src/tui_test.sd  synthetic events and ANSI oracle
  gui_core/src/gui_core.sd portable window/widget model, events and layout tree
  gui_platform/src/gui_platform.sd window/surface/text/input contract (X11 on Linux, AppKit on macOS)
  gui_native_bridge/src/gui_native_bridge.sd bounded clipboard bridge over gui_platform (UI6 first slice)
  vtbuf/src/vtbuf.sd   deterministic ANSI consumer used as the test oracle
  cli/src/cli.sd       argv scanning (flags, options, positionals)
  fs/src/fs.sd         recoverable text read/write/append, fatal wrappers, lines
  sort/src/sort.sd     stable int/string sorts and count/key row ordering
  group/src/group.sd   count equal strings and keep top N without the Map cap
  test/src/test.sd     named assertions with got/want diagnostics
  json/src/json.sd     flat JSON DOM (arena), bounded safe validator/parser, serializer and canonical form
  toml/src/toml.sd     minimal manifest TOML ([section] + key = "value")
  process/src/process.sd argv/shell process helpers over the runtime builtins
  cache/src/cache.sd   content-addressed artifact cache with atomic publish
  store/src/store.sd   canonical lock, store entry and file-set helpers
  net/src/net.sd       IPv4/IPv6 parsing and bounded DNS A/AAAA lookup
  guard/src/guard.sd   host:port dial targets and public-address (SSRF) policy
  log/src/log.sd       append-only UTC-stamped log with a size cap
  http/src/http.sd     bounded HTTP/1.x client, server and response builder
  web/src/web.sd       bounded same-host crawler for origin-relative links
  web_framework/src/web_framework.sd request context, named route parameters, duplicate-aware query parsing, middleware and module permissions
  web_auth/src/web_auth.sd session tokens, strict Bearer extraction, secure cookies and local-auth helpers
  web_auth_oidc/src/web_auth_oidc.sd OIDC discovery, PKCE exchange and ID-token verification
  web_auth_oidc_config/src/web_auth_oidc_config.sd strict provider configuration and identity mapping mode
  web_auth_oidc/src/web_auth_oidc_postgres_libpq.sd reusable PostgreSQL-backed JWKS cache and refresh policy
  web_auth/src/web_auth_postgres.sd users, session-revoking account status, and PostgreSQL RBAC persistence
  web_auth/src/web_auth_postgres_libpq.sd libpq users, session-revoking account status, and PostgreSQL RBAC persistence
  web_framework/src/web_modules_postgres.sd dependency-ordered module migrations
  postgres/src/pg_migrations.sd versioned PostgreSQL migrations with SQL fingerprints
  postgres/src/pg_migrations_libpq.sd transactional migrations over libpq
  web_framework/src/web_modules_postgres_libpq.sd module migrations over libpq
  web_template/src/web_template.sd escaped HTML interpolation for trusted templates
  sync/src/sync.sd     shared words, futex waits and blocking locks between tasks
  io/src/io.sd         epoll, eventfd, timerfd and sockets named over one trap
  channel/src/channel.sd bounded message queues between tasks in a shared page
  task/src/task.sd     a worker-slot table over those queues and one answer queue
  mem/src/mem.sd       task arena budget arithmetic and this desk's live/peak
  crypto/src/crypto.sd SHA-256, HMAC, HKDF, MGF1, AES-256-GCM, X25519, SHA-384
  crypto/src/argon2.sd BLAKE2b and Argon2id over kernel-only memory
  password/src/password.sd Argon2id password hashing with pure-Seed crypto and getrandom
  asn1/src/asn1.sd     strict DER tag-length-value reader
  bignum/src/bignum.sd Montgomery modular arithmetic
  rsa/src/rsa.sd       RSA public key reader, PKCS#1 v1.5 and PSS verifiers
  ecdsa/src/ecdsa.sd   ECDSA P-256 and P-384 point reader and signature verifier
  x509/src/x509.sd     X.509 certificate reader and name matching
  tls/src/tls.sd       TLS 1.3 records and client sessions over those libs
  db/src/db.sd         shared database value and result types
  sqlite/src/sqlite.sd SQLite 3 driver over the system library
  postgres/src/postgres.sd native PostgreSQL v3 protocol client
  postgres/src/postgres_ffi.sd optional libpq wrapper
  mysql/src/mysql.sd   pure Seed MySQL/MariaDB text-protocol client
  varint/src/varint.sd LEB128 unsigned and zigzag integers over bytes/Buf
  valkey/src/valkey.sd RESP2 client for Valkey/Redis over a kernel TCP socket
  checksum/src/checksum.sd CRC-32 (IEEE) and Adler-32, incremental
  random/src/random.sd xoshiro256** PRNG, ranges, bytes and shuffle
  format/src/format.sd decimal/hex/bin/oct, padding, join and f64 display
  hash/src/hash.sd     open-addressing string/int maps above the Map cap
  pool/src/pool.sd     fixed-capacity slab of fixed-size objects
  flat_tree/src/flat_tree.sd index-addressed tree arena
  datetime/src/datetime.sd UTC civil dates and times over Unix seconds
  */tests/*.sd         self-checking programs, one `ok` line on success
  run-tests.sd         Linux/macOS runner (Seed); builds the compiler from ../seed-lang
  run-tests-windows.sd Windows runner (Seed); drives the native seedc
```

Each library has one primary module (some have additional source modules)
and can be imported as a subset without duplicate definitions. Functions carry
a package prefix (`text_`, `cli_`, `fs_`).

The compiler resolves source imports textually; `seed.toml` declares local
source trees for the installed project build. The original starter packages
`text`, `cli` and `fs` are tested together by the real `sortfield` consumer.

The web packages are explicitly experimental. `net_try_read(f, n)` returns
read failures as `Result` and caps a read at 1 MiB. `net_ipv4_parse` returns an
IPv4 address as a network-order integer; fill `buffer(4)` with
`net_ipv4_octet(address, i)` before calling `net_listen` or `net_connect`.
`net_ipv6_parse` returns eight 16-bit groups; `net_ipv6_octets` converts them
to the 16-byte form required by `net_listen6` and `net_connect6`, while
`net_ipv6_format` emits canonical compressed text. IPv6 zone IDs and embedded
IPv4 notation are unsupported. TCP connect calls are bounded to 10 seconds;
socket reads and writes use separate caller-configured timeouts. TCP and UDP
accept explicit IPv6 addresses. `net_dup(file)` creates a close-on-exec file
handle with independent ownership while sharing the same kernel socket and
listener backlog. `net_accept_wait(listener, shutdown)` blocks until a client
or shutdown connection arrives; `Err(-1)` identifies the shutdown listener and
other error payloads are Linux errno values. `net_dns_ipv6` queries an IPv4 or IPv6
resolver for AAAA records and returns eight groups. Both A and AAAA queries
follow up to eight CNAME aliases. `net_udp_exchange6` sends one bounded
datagram and waits up to two seconds for a response.
`net_dns_ipv4(name, resolver, port)` and `net_dns_ipv6(name, resolver, port)`
query explicit resolvers for A and AAAA records; resolver bytes may be IPv4 or
IPv6. Their `_system` forms try valid nameservers from `/etc/resolv.conf` in
configured order, regardless of address family; both follow up to eight CNAME
aliases and apply `search`, `domain`, and `options ndots` candidate ordering.
They honor `options timeout` (default 5 seconds, range 1–30) and `attempts`
(default 2, range 1–5); explicit resolver functions retain a two-second
timeout. System lookup honors `files` and `dns` source order from the `hosts:`
line in `/etc/nsswitch.conf` and reads `/etc/hosts`. Other NSS modules and
action clauses, including mDNS, are not implemented. Non-Linux resolver sources
are not implemented. DNS
transaction IDs use Linux `getrandom(2)`, and UDP sockets connect to the
selected resolver so the kernel filters replies by source.
`http_read_request` and `http_read_response` accumulate socket reads up to the
declared `Content-Length` or the terminating chunk. Responses without either
framing header are read through connection EOF; HTTPS accepts that delimiter
only after a clean TLS `close_notify`. Socket errors and partial writes are
returned as `Result`. Parsers reject control bytes in header values, invalid
Host whitespace, invalid method tokens, request targets over 8 KiB or with
control bytes/fragments, duplicate framing headers, and bytes after a framed
message. Outgoing HTTP and HTTPS GETs accept only bounded origin-form targets
with visible ASCII, valid percent escapes and no fragments; supplied Host
values are checked before being written to the request header.
HTTP request reads use a 30-second total deadline for
headers and body; `http_read_request_with_timeout` and
`http_serve_routes_connection_with_timeout` accept a custom deadline from 1 to
600,000 ms. `http_write_all` also enforces a total 30-second write deadline;
`http_write_all_with_timeout` accepts a custom 1..600,000 ms total deadline.
`http_serve_routes_connection_with_timeouts` sets independent total read and
write deadlines for a persistent route connection.
`http_parse_request_with_limits` and `http_read_request_with_limits` accept
per-request header and body limits. `http_serve_routes_connection_with_limits`
applies them on the server; configured values may lower but cannot exceed the
compiled ceilings of 64 KiB for headers and 1 MiB for bodies.
An expired request receives HTTP 408 on route servers and closes the
connection. Other HTTP socket operations use a 30-second I/O timeout.
`http_get_ipv4` and `http_get_ipv6` make one-shot requests to numeric
addresses. `http_get_host` and `http_get_host6` use explicit DNS servers for
A and AAAA respectively; `http_get` tries system IPv4, then IPv6 resolution
and transport. The IPv6-only integration test makes local DNS return NXDOMAIN
for A and `::1` for AAAA, then checks that `http_get` reaches the IPv6-only
HTTP server. `http_parse_url` validates bounded HTTP URLs and
`http_get_url` follows a caller-bounded number of same-origin redirects
(maximum 10); cross-origin redirects are rejected. `http_routes()` creates a route table,
`http_routes_add` registers exact-path GET responses, and
`http_serve_routes_once` handles one accepted connection. Duplicate paths use
the last registered body. `http_serve_text_once` is the single-route shortcut;
`http_response` builds a text response and rejects control bytes or reason
phrases longer than 128 bytes to prevent response splitting.
`http_serve_routes_connection(socket, ref routes, max_requests)` handles
sequential HTTP/1.1 requests and HTTP/1.0 requests that opt into keep-alive,
honors `Connection: close`, and closes the socket on errors or when the request
limit is reached. It does not support pipelining.
`http_serve_routes_n(listener, ref routes, max_connections)` owns the listener,
serves up to the requested number of connections in sequence, closes the
listener and returns the handled count or an accept/write error. For explicit
concurrency, `http_serve_routes_pool(listener, ref routes, max_connections,
max_workers)` serves a bounded number of connections with at most 64 in-flight
task workers. It owns and closes the listener, stops accepting while at its
worker limit (leaving excess connections in the kernel backlog), and joins all
workers before returning. Route tables are encoded once with a 1 MiB limit and
decoded privately by each connection task. Each task serves up to 100 requests
on its connection. When full, the dispatcher waits for any worker to finish,
reaping completed tasks out of order so one slow connection does not block a
slot released by a faster one. Client disconnects and request-level socket
failures are isolated to that connection, so later clients can still be served.
The route-pool integration test resets a client during a partial request,
checks that its response-write failure is counted, and then verifies later
clients still complete.
`http_server_config_default()` returns the shared `HttpServerConfig` used by
HTTP and HTTPS, and it is the single way to go past the defaults. Its fields
set the finite pool's connection and worker caps, requests per connection,
header and body byte limits, and total request-read and response-write
deadlines (1..600,000 ms). `http_serve_routes_pool` keeps the plain
Result-returning defaults; the `*_pool_configured_stats`,
`*_until_shutdown_configured_stats`, and `*_until_signal_configured_stats`
nuclei apply the configuration to every accepted connection, including
reusable workers, and return `HttpPoolStats` (`accepted`,
`completed_clients`, `failed_clients`, `error`); the error string carries
listener or server-configuration failures and individual client failures
remain in the counters. Shutdown and signal servers run until stopped, so
`max_connections` is not a lifetime cap for those variants; their worker
count and per-connection limits still apply. `*_until_shutdown_configured_stats`
runs the bounded pool until a connection arrives on a second shutdown
listener; bind that listener to loopback or a trusted administrative
network: any connection is a stop signal. `*_until_signal_configured_stats`
blocks SIGINT and SIGTERM and uses Linux `signalfd` to stop the pool; call
it before creating other threads, the blocked signal mask is inherited by
its workers and restored when the server returns, and it owns the listener
and its internal wake listener. Header and body values may be reduced up to
the compiled ceilings of 64 KiB and 1 MiB; invalid settings are rejected
before accepting clients.
Applications can still use `http_serve_text_worker(socket, path, body)` in a
custom accept loop. Statement-form `spawn` and task pool marks support bounded
dispatch without one named task handle per connection; unhandled tasks are
joined before their function returns.
`http_serve_static_text_once` serves regular files up to 1 MiB beneath a root
directory. Linux `openat2` enforces the root boundary even through symlinks;
requests requiring `openat2` need Linux 5.6 or newer. `web_crawl_host` accepts
an explicit DNS server, while
`web_crawl` uses `/etc/resolv.conf`; both return DNS failures as a `Result`.
Applications can use the bounded route loop or provide their own accept loop.
Chunked request/response bodies are decoded with bounded trailers; chunk-size
extension scans stay within the current line so many small chunks do not cause
quadratic rescans. Parser tests accept exactly 1 MiB bodies and reject the next
byte for both requests and responses. Pipelining remains unsupported. The optional
`http/src/http_tls.sd` module adds a verified IPv4/IPv6 HTTPS GET client using
OpenSSL 3. System trust roots, hostname validation and SNI are enabled; a PEM
CA file can be added for private PKI. URL requests support same-origin,
bounded redirects. The HTTPS server loads a PEM certificate chain and key;
`https_serve_routes_once` handles one request, while
`https_serve_routes_connection(socket, cert, key, ref routes, max_requests)`
serves bounded sequential HTTP/1.1 requests and HTTP/1.0 keep-alive requests on
one TLS connection. Each request has a 30-second total header/body deadline;
`https_serve_routes_connection_with_timeout` accepts a custom deadline from 1
to 600,000 ms. Expired requests receive HTTP 408 and close the connection. The
TLS client and server bound each complete write to a total 30-second deadline;
`https_serve_routes_connection_with_timeouts` lets the server choose a separate
1..600,000 ms total response-write deadline. The
final response closes the connection; pipelining is not supported.
`https_serve_routes_connection_with_limits` also applies per-request header
and body limits up to the compiled 64 KiB and 1 MiB ceilings.
`https_serve_routes_n` owns the listener and serves a bounded number of
connections sequentially. `https_serve_routes_pool(listener, cert, key,
ref routes, max_connections, max_workers)` provides bounded TLS connection
tasks with backpressure, up to 64 workers, and joins all accepted tasks before
returning. The certificate chain and key are validated before accepting
clients. Each worker owns its TLS context and socket; failed client handshakes
do not stop the pool. During `SSL_accept`, a nonblocking handshake loop waits
for socket readiness under one 10-second monotonic deadline, including peers
that send data slowly. HTTP requests then use their separate total deadline.
Route tables are copied through the same 1 MiB bound as HTTP.
When saturated, the dispatcher
waits for any worker to finish and reaps it before accepting more clients. FFI
programs use pthread-backed tasks with isolated glibc thread-local storage.
The controlled-shutdown APIs use a fixed set of reusable accept workers. Each
worker owns close-on-exec duplicates of both listeners, handles many
connections, and is restarted by the supervisor after its bounded lifetime.
The shutdown integration tests hold one partial request while another worker
serves two completed connections, then verify that the in-flight request drains
before returning stats (three accepted and completed in total).
Deterministic HTTP and HTTPS supervisor tests force invalid-listener `EINVAL`
and descriptor-exhaustion `EMFILE` during listener duplication, then verify
error reporting and descriptor cleanup. The HTTPS pool also rejects a
certificate and key mismatch before accepting clients. Broader repeatable
failure injection and validation across a documented platform matrix are still
needed before a production support claim.
`https_serve_routes_pool_with_limits` also sets requests per connection and a
total request deadline from 1 to 600,000 ms; the shorter function uses 100
requests and 30 seconds. `https_serve_routes_pool_with_limits_stats` returns
the same `HttpPoolStats` counters for accepted connections, completed clients
and isolated worker failures. Its `error` field reports listener, certificate
or server-configuration failures.
`https_serve_routes_pool_with_timeouts` and its `_stats` variant independently
set the response-write deadline; older pool APIs retain the 30-second default.
`https_serve_routes_until_shutdown_stats` provides the same controlled stop
and worker drain through a second listener. It validates the certificate and
key before serving and owns both listeners. Keep the shutdown listener on
loopback or a trusted administrative network because any connection requests
server shutdown.
`https_serve_routes_until_shutdown_with_timeouts_stats` and
`https_serve_routes_until_signal_with_timeouts_stats` configure separate
request-read and response-write deadlines for their workers.
`https_serve_routes_until_signal_stats` uses Linux `signalfd` for SIGINT and
SIGTERM while preserving the same in-flight request drain. Call it before
creating other threads; the blocked signal mask is inherited by pool workers
and restored when the server returns.
Importing it adds a runtime dependency on `libssl.so.3` and the glibc loader.
The HTTPS client and server ignore `SIGPIPE` process-wide so an OpenSSL write
to a reset peer becomes a connection error instead of terminating the process.
The HTTPS integration tests reject plaintext handshakes and mismatched server
keys, reset a partial ClientHello during TLS setup, and reset clients inside the
pool; later verified clients still succeed.
They also reject expired certificates. General middleware and browser
automation are not implemented yet.

## Starter libraries and support

| Package | Use | Status |
|---|---|---|
| `text` | byte-based search, trimming, splitting, lines, integer parsing, base64 in both directions, hex and shell-style glob matching | starter |
| `cli` | argv flags, option values, positionals and usage text | starter; schema-free |
| `csv` | RFC 4180-shaped rows: quoted cells, doubled quotes, embedded newlines and row formatting | starter; `csv_parse_into` reports malformed input as `Err`, `csv_parse` keeps the die contract |
| `fs` | recoverable text I/O, lines, scope-owned output files, globbing with `**`, and temporary paths | starter; `fs_glob`/`fs_glob_rec`, `fs_temp_dir`/`fs_temp_file` |
| `scan` | allocation-free scans over borrowed byte views | specialized |
| `json` | flat JSON DOM, serializer, bounded syntax validation and safe parse wrapper | starter; caller checks root type, fields and domain constraints (`tests/json_test.sd`); `json_parse_into` reports malformed input as `Err`, `json_parse_into_fatal` keeps the die contract |
| `net` | IPv4/IPv6 parsing, TCP/UDP sockets and bounded DNS A/AAAA lookup | experimental; callers choose address family explicitly |
| `guard` | `host:port` dial-target splitting and a publicly-routable policy over v4 and v6 octets, v4-mapped included | starter; it decides, it never dials — resolve the name with `net` first, or a public name pointing at 127.0.0.1 walks past the check |
| `log` | one append-only file per caller: UTC millisecond stamps, a 1 MiB cap and a tail-rewriting rotation | starter; the cap is a `const`, a failure is dropped rather than fatal, and it reads the clock with byte reads so it starts as an unprivileged user where `sync` and `channel` cannot |
| `http` | bounded HTTP/1.0/1.1 parser, text server, static files, IPv4/IPv6 HTTP clients, optional verified HTTPS client and server | experimental; bounded HTTP and HTTPS pools, HTTP/2 absent |
| `web` | bounded breadth-first crawl over hostname and local links | experimental; max 64 pages, no TLS/JavaScript |
| `sync` | shared atomic words, futex park/wake and a blocking lock between spawned tasks | experimental; Linux x86-64 and macOS arm64 (cooperative futex scheduler; `peek64`/`poke64` and `futex` are refused on Windows) |
| `io` | the traps one event loop needs, named: epoll, eventfd, timerfd, sockets, clocks | experimental; Linux x86-64 runs the epoll/eventfd/timerfd module, macOS arm64 runs `io_macos.sd` (poll(2) readiness and EVFILT_SIGNAL for signalfd) with the same API. Deliberately thin — it exports functions and predicates, never a constant, so a caller writes no `unsafe` |
| `channel` | bounded message queues between tasks: one shared page, whole messages in order, a drain-then-report close, and a descriptor for `poll` only on the queues a caller arms | experimental; Linux x86-64 and macOS arm64 for the same cooperative scheduler as `sync` — `channel/tests/channel_bench.sd` has the cost against a socketpair |
| `task` | a table of worker slots over those queues, one shared answer queue and one descriptor for the whole pool | experimental; Linux x86-64 and macOS arm64 (cooperative futex scheduler, so no Linux parallel speedup) and not an M:N scheduler — the caller owns the `spawn` loops; `task/tests/task_bench.sd` has the cost against a socketpair per slot at sixteen live workers |
| `mem` | arena segment arithmetic for sizing a task's allocations, plus this desk's live and peak water marks | experimental; the budget constants describe the hosted Linux runtime, where a task's carved segments are capped at 8 MiB and go back to the parent only when the task exits |
| `crypto` | SHA-256, SHA-384, HMAC, HKDF, MGF1, AES-256-GCM and X25519 written in Seed against the kernel alone | experimental; the portable table AES is not constant-time (hardware AES-NI is used when present, and the TLS session layer refuses to run without it), MGF1 exists for `rsa`'s PSS padding, and signatures are verified by `rsa`, not here |
| `asn1` | strict DER reader: tags, definite lengths, OIDs, integers, printable strings and UTCTime/GeneralizedTime | experimental; refuses BER, indefinite length and non-shortest lengths, reports failure as `false` and never panics on untrusted bytes |
| `bignum` | Montgomery modular multiply and power in base 2^31 limbs, big-endian bytes in and out | experimental; odd moduli up to 4216 bits, verification-sized work only — no division, no inverse, no constant-time exponentiation |
| `rsa` | RSAPublicKey DER reader with PKCS#1 v1.5 and PSS SHA-256 signature verification over it | experimental; verifies, never signs; no chain building, keys of 256–516 bytes, and no blinding, so the arithmetic follows the signature |
| `ecdsa` | ECDSA over NIST P-256 with SHA-256 and P-384 with SHA-384: SPKI and certificate point reading, DER and raw `(r, s)` verification, on-curve checks | experimental; verifies, never signs; no constant-time path — a scalar multiplication's shape follows the scalar |
| `x509` | X.509 certificate fields, validity window and RFC 6125 name matching over the caller's DER | experimental; parses and reports, verifies no signature and builds no chain — `rsa` and `ecdsa` do the verification |
| `tls` | TLS 1.3 records, client sessions and a shape for a caller that owns its transport, all over `crypto`, `x509`, `rsa` and `ecdsa` | experimental; client only — TLS 1.2, a server and Windows are open; `tls/tests/run_tls_interop.sd` runs it against an OpenSSL server |
| `db` | shared `DbValue`/`DbResult`, accessors and blob hex conversion | starter; a float cell exposes its exact text because the language has no f64 conversion |
| `sqlite` | SQLite 3: open, scripts, prepared queries, typed rows, blobs and `?` parameters | starter; uses the system SQLite (`winsqlite3.dll` on Windows) |
| `postgres` | native PostgreSQL v3 protocol (cleartext/SCRAM-SHA-256 auth, simple and extended queries, typed text results) plus the `postgres_ffi` libpq module and `pg_migrations`/`pg_migrations_libpq` migration ledgers in the same package | experimental; native has no TLS or MD5 yet, IPv4/IPv6 literals, one result set per query; the libpq module needs `libpq.so.5`/`libpq.dll`/Homebrew `libpq` |
| `mysql` | pure Seed MySQL/MariaDB text protocol: native and caching_sha2 fast auth, typed rows and `?` parameters | experimental; IPv4 literals only, no TLS, DNS, `LOCAL INFILE` or binary prepared statements |
| `varint` | LEB128 unsigned 64-bit and zigzag i64, streaming append and exact-size encoders | starter; malformed input is `Result.Err`; `varint_next_*` avoids passing one variable as both value and `ref` |
| `valkey` | RESP2 client for Valkey/Redis: connect, AUTH, PING/GET/SET EX/DEL/EXPIRE/INCR/SADD/SMEMBERS/SREM over a plain socket | experimental; no TLS, pool or cluster yet, IPv4 literals only; a test uses a scripted loopback server |
| `checksum` | CRC-32 (IEEE) and Adler-32 with incremental init/update/final | starter; the CRC is bitwise on purpose — a lookup table would be a mutable global tasks cannot read |
| `random` | xoshiro256** with ranges, bytes, fill and Fisher-Yates shuffle | starter; deterministic per seed, not cryptographic |
| `format` | explicit decimal/hex/binary/octal, padding, join, bool and f64 display | starter; finite f64 only, gated by `format_f64_finite_ok()` (true on Linux x86-64, Windows x86-64 and macOS arm64) |
| `hash` | open-addressing `MapStrInt` and `MapIntInt` above the builtin Map's 2048-entry cap | starter; capacity is fixed at creation and a full table dies with the fix |
| `pool` | fixed-capacity slab of fixed-size objects with a freelist and byte/word accessors | starter; 8-byte slot granularity, full slab returns -1 |
| `flat_tree` | index-addressed tree arena with parent/first-child/next-sibling links | starter; removing a node with children is refused, freed slots are reused |
| `datetime` | UTC civil dates and times over Unix seconds: convert, validate, format, parse and add | starter; Gregorian years 0..9999, no timezone database and no leap seconds |

### Databases

`db` is the shared vocabulary: `DbValue` has kind `0` null, `1` int, `2` float,
`3` text, `4` blob, and `DbResult` holds flat row-major values plus `affected`,
`last_id` and `error`. A float cell keeps the exact server text (the language
has no int-to-f64 conversion yet) and a blob cell keeps lowercase hexadecimal
(the compiler does not allow a `bytes` struct field); `db_hex_decode` returns
the bytes.

`sqlite` opens with `sqlite_open(path)`, runs scripts with `sqlite_exec`, and
runs one prepared statement with `sqlite_query` or `sqlite_run` (positional
`?` parameters). Native `postgres` opens with
`pg_connect(host, port, user, password, database)`, which returns
`Result[file, string]`; `pg_query`/`pg_run` borrow that socket and use `$1..$n`
parameters through the extended query protocol. The `postgres_ffi` module in the same package keeps the libpq
wrapper with `pgf_*` functions and opaque integer handles for comparison or for
`sslmode`/MD5 servers. `mysql` returns `Result[file, string]` from
`mysql_connect`, and the caller passes the socket by reference to
`mysql_query`/`mysql_run` with `?` parameters. All drivers return the same
`DbResult`, so a program can render or serialize rows without driver-specific
code.

Dependencies are deliberately small. SQLite is the system library (Windows
10/11 ships `winsqlite3.dll`; macOS ships `/usr/lib/libsqlite3.dylib`). The
source names the Linux SONAME; the compiler maps `libsqlite3.so.0` to the
Windows and macOS names, so a compiler older than that mapping can only load
the SQLite FFI on Linux. Native PostgreSQL has no client-library dependency: it
speaks protocol v3 over the core TCP builtins. The `postgres_ffi` module is the optional
libpq comparison/fallback and needs `libpq.so.5`, `libpq.dll` on `PATH`, or
`brew install libpq` on macOS (keg-only, mapped to
`/opt/homebrew/opt/libpq/lib/libpq.5.dylib`). MySQL has no client-library
dependency either. Because the portable Seed resolver is Linux-only,
`mysql_connect` accepts an IPv4 literal and `pg_connect` accepts IPv4 or IPv6
literals; neither performs DNS.

TLS is not built into the native drivers. The `postgres_ffi` module exposes libpq's
`sslmode` in the conninfo string, which is the current path for TLS and for
MD5-only servers. SQLite has no network surface, and MySQL TLS /
`caching_sha2_password` full authentication remain open.

`db`, `sqlite`, `mysql` and native `postgres` are in `tests/units.txt`.
The `postgres_ffi` module's tests are opt-in because the dynamic loader needs
libpq before `main` runs. `postgres` declares `libpq.so.5` in `system_requires`
and the runner SKIPs those tests by name when it is absent.

`postgres/tests/postgres_bench.sd` compares the two drivers on the same
statements. On the Linux host used for this work, 200 simple selects took
18 ms native and 21 ms through libpq; 200 extended-protocol selects with one
parameter took 22 ms native and 19 ms through libpq. Those numbers exclude
connection setup and are dominated by the server and network, so treat them as
a harness rather than a portable score.

The cost of verifying with them, measured by `rsa/tests/bench.sd` (outside the
suite) on the Debian 13 host below: a 2048-bit key set-up, `bn_new`, is
2.16 ms — nearly all of it is R squared, built with one doubling per bit — and
one `rsa_verify_sha256` over the fixture certificate is 1.26 ms, with the
SHA-256 of the 974-byte DER beside it at 40 µs. `rsa_verify_pss_sha256` is
1.31 ms on the same key: the same modular power, plus the seven SHA-256 blocks
that make the MGF1 mask. A leaf and its issuer therefore cost about 7 ms, which
is verification work, not a per-request tax: the context is built once per
public key and reused. The Void host that measured these first had 2.1 ms and
1.4 ms for the same two numbers.

`ecdsa/tests/bench.sd`, also outside the suite, is the same question for an
ECDSA P-256 certificate on that Debian host, and it repeats the RSA figures to
within a few percent. One `ecdsa_verify_der` is 9.3 ms and decoding the point
from a SubjectPublicKeyInfo is 60 µs. The time is the scalar multiplication and
not the arithmetic around it: a verification is one 256-step double-and-add over
both scalars at once, about eight thousand field multiplications at 1.27 µs
each, while the two Fermat inversions the identity needs — 545 µs for the
scalar's modulo the group order, 495 µs for the point's modulo the field — are
one ms between them. A windowed multiply would trade a few hundred extra
multiplications for most of those additions and is the obvious next cut;
until then an ECDSA chain is roughly seven times the verification cost of an RSA
one, which is verification work per public key and not a per-request tax.

## Platform support

The supported target is Linux x86-64. The full library suite, including installed consumers and HTTP/HTTPS
integrations, reported **90 pass / 0 fail / 0 skip** on the 2026-12-10 Linux
run (Void Linux, kernel 7.2.15_1) with the runner rebuilt from `run-tests.sd`.
The earlier **84 pass / 0 fail / 5 skip** used a runner binary built before
`ad50144`, which fixed the `system_requires` probe; that stale binary still
reports six skips here. Rebuild `run-tests` after editing the runner source.
Earlier runs passed 51/51, 45/45 and 37/37 as the suite grew; the records remain
in git. The configurations were:

| Userspace | Kernel | Runtime |
|---|---|---|
| Debian `13` x86-64 | `6.12.117+deb13-amd64` | glibc `2.41`, OpenSSL `3.5.7` |
| Void Linux | `7.2.15_1` | glibc `2.41`, OpenSSL `3.6.5` |
| Ubuntu `24.04.5` userspace in a rootless namespace | host `7.2.15_1` | glibc `2.39`, OpenSSL `3.0.13` |
| Ubuntu `24.04.5` under QEMU/KVM | `6.8.0-147-generic` | glibc `2.39`, OpenSSL `3.0.13` |

The Ubuntu VM used loopback networking and the host's KVM CPU virtualization;
it did not test a physical Ubuntu host or other kernel versions. Other
distributions, kernel versions and operating systems are not yet validated.

| Feature | Runtime requirement and limit |
|---|---|
| Core, TCP/UDP, HTTP | Linux x86-64 syscall ABI; compiler output is static by default. Task pools require glibc pthread support. macOS arm64 uses the BSD syscall bridge in `../seed-lang/compiler/macos_arm64.sd`, and ad-hoc signing is a separate `codesign` step. |
| macOS arm64 | The gate runs every package in `tests/units.txt` plus `io` from the overlay, including `db`, `sqlite`, `mysql` and native `postgres`: text, cli, json, i18n, scan, log, asn1, bignum, rsa, ecdsa, x509, crypto, fs, guard, net, http, web, tls, sync, channel, task, markdown, template, mem, io, db, sqlite, mysql and postgres. `sync`/`channel`/`task` run on a cooperative futex scheduler, so they keep their API and ordering but not Linux's parallel speedup. `io` uses `poll(2)` for level-triggered readiness and `EVFILT_SIGNAL` for `signalfd`. the `postgres_ffi` module is opt-in there because Homebrew's `libpq` is keg-only. |
| Windows library runner | Seed (`run-tests-windows.sd`) driven by the native `build/seedc.exe`; it compiles and runs the portable package tests plus `sortfield` and the net-hostname tool. Missing declared DLLs are skipped by default; `--install-deps` (or `SEED_INSTALL_DEPS=yes|no|ask`) asks for authorization, installs MSYS2 UCRT64 through `winget` if needed, installs `openssl`/`libsodium`/`postgresql` packages through `pacman`, and adds `C:\msys64\ucrt64\bin` to the runner PATH, creating the expected `libsodium.dll`, `libssl-3-x64.dll` and `libcrypto-3-x64.dll` aliases. The `seed` project tool (`seed-lang/tools/seed/seed_project.sd`) applies the same authorized dependency flow to a project's `system_requires` before Windows `check`/`build`/`run`/`test`/`pkg verify`/`pkg install`. The current full run with dependencies reports pass=62 fail=0 skip=0; without optional DLLs it reports pass=54 fail=0 skip=8. `io`, `sync`, `channel`, `task` and `mem` are Linux-only; `process` and `build` are opt-in because they wrap commands in `/bin/sh`, `tls`, `rsa`, `ecdsa` and `log` are opt-in. Shell integration suites are not run. |
| Shared words (`sync`, `channel`, `task`) | `peek64`/`poke64` reach the addresses the program maps itself, so these packages run on stock hosted kernels. The boot-time `[0x1000,0x5000)` window is best-effort on hosted targets (2026-12-09; bare metal keeps the hard failure): a kernel with `vm.mmap_min_addr` above `0x1000` no longer aborts startup. Measured on the Void host (`mmap_min_addr` 65536): the full suite, `sync` included, runs unprivileged. Indexing a `bytes` one element at a time reaches the same values without the window, which is how `log` reads its clock. |
| HTTP static files | Linux `openat2` (kernel 5.6 or newer) to enforce the document root through symlinks. |
| DNS system lookup | Linux `/etc/resolv.conf`, `/etc/hosts`, and the `files`/`dns` sources in `/etc/nsswitch.conf`; other NSS modules and non-Linux resolver sources are unsupported. |
| IPv6 | Kernel and host must have IPv6 enabled. Loopback integration coverage is skipped when `::1` is unavailable. |
| HTTPS client/server | Optional dynamic dependency on `libssl.so.3`, glibc, and its dynamic loader; TLS support requires OpenSSL 3. |
| SQLite | System `libsqlite3.so.0`, Windows `winsqlite3.dll`, or macOS `/usr/lib/libsqlite3.dylib`; no bundled SQLite. |
| PostgreSQL (native) | No external library; IPv4/IPv6 literals, text-format results, no TLS or MD5 yet. |
| PostgreSQL (`postgres/src/postgres_ffi.sd`) | Optional `libpq.so.5`, `libpq.dll` on `PATH`, or Homebrew `libpq`; the text result format is used. |
| MySQL | Core TCP only; IPv4 literals, no DNS resolver, no TLS and no `caching_sha2_password` full authentication. |

This is a limited validation record, not a claim that every Linux distribution
or kernel in these ranges has passed the suite.

## What the libraries already found

Writing `fs` and the tests surfaced two `seed-lang` bugs, both fixed in the
compiler:

- a `let` copy of an enum copied only `$tag`, so `Some(v)`/`Ok(v)` lost the
  payload;
- a `return` of another function's enum did the same.

They also drove `List` returns: `text_lines`, `text_split_once`,
`fs_try_read_lines` returns `List[string]` naturally, and the
compiler now gives the callee's descriptor to the caller's let.

`len` of a `List` field reached through a struct `ref` used to read the address
of the ref slot instead of the pointed-to descriptor and report a stale length;
`json` exposed it and it is fixed in `seed-lang` (`list_field_len_ref`
intersection test). A `ref List` parameter itself is sound. The parser still
buffers each container's member indices, because a flat DOM needs each
container's member region contiguous and a child writing into the shared array
would interleave with its parent.

The JSON DOM is flat (`List[JsonNode]` plus string/member arrays, `ref` readers)
because a recursive value enum would copy the subtree at every pass; see the
comment at the top of `json/src/json.sd`. `json_parse_into` validates the
document and reports malformed input through `Result` — the safe default for
external input. `json_try_parse` does the same with explicit byte and nesting
limits, and `json_parse_into_fatal` keeps the old die contract for trusted,
repo-local files.

They also drove `try_read_file`, List payloads and user resources:
`fs_try_read_text` is the recoverable read, `fs_try_read_lines` returns
`Result[List[string], string]`, and `FsOut` is a scope-owned output file whose
generated drop closes it (`fs_out_open`/`fs_out_write`). The fatal forms are
named for it: `fs_read_text_fatal` and `fs_read_lines_fatal`.

## Running

Linux and macOS use the Seed runner (compile it once with the sibling
compiler, then run it):

```sh
../seed-lang/.build/seedc run-tests.sd run-tests
./run-tests
```

It builds `seedc` once through `../seed-lang/tools/seed/seedbuild.sd`, then
compiles and runs every test directly, installs the toolchain into a temporary
prefix, and builds, checks, tests and runs `sortfield` with `text`, `cli` and
`fs` declared as local dependencies.
The artifact cache does cover the transitive import closure --
`tests/seedbuild.sh` step 5b/5c in seed-lang pins it -- but compiling the
individual tests directly keeps that part independent of cached entries.

Windows uses the Seed runner, compiled once with the native compiler:

```powershell
..\seed-lang\build\seedc.exe run-tests-windows.sd run-tests-windows.exe windows
.\run-tests-windows.exe
```

It compiles the portable package tests and runs each one, then builds and
checks `sortfield` and the net-hostname tool. `--package text,cli,fs` selects
a subset, `--seedc PATH` reuses an existing compiler, `--lang DIR` points at a
non-sibling language checkout, and `--include-linux-only` opts into the
Linux-only packages. On the current runtime the portable set reports
**pass=40 fail=0**. The Linux-only `io`, `sync`, `channel`, `task` and `mem`
packages are skipped; `process` and `build` are opt-in because they wrap
commands in `/bin/sh` with POSIX quoting, `tls`, `rsa`, `ecdsa` and `log` are
opt-in because of current Windows compiler/runtime gaps, and the libpq module
is opt-in because running it needs `libpq.dll` on `PATH`. The shell
integration suites are reported as skipped.

## Using a library

```seed
import "../seed-libs/text/src/text.sd";

fn main() {
  let lines = text_lines("a\nb\n");
  print(len(lines));
}
```

A single-file build resolves the import relative to the file. A **project**
build (`seed build`) keeps imports inside the project, so vendor the package
under `src/deps` and declare it in `seed.toml`:

```sh
mkdir -p src/deps
cp -R ../seed-libs/text src/deps/text
```

```toml
[dependencies]
text = "src/deps/text"
```

```seed
import "deps/text/src/text.sd";
```

HTTPS is an optional module and requires OpenSSL 3 at runtime:

```seed
import "../seed-libs/http/src/http_tls.sd";

fn main() {
  let response = https_get_url("https://example.com/", 5);
  if !http_response_ok(response) { die(response.error); }
  print(response.body);
}
```

`https_get_url` verifies certificates and hostnames using system trust roots;
it follows at most the requested number of same-origin redirects. For private
PKI, use `https_get_url_with_ca(url, redirects, "./ca.pem")` to add a PEM CA
bundle while keeping system roots enabled.

For a bounded sequential server, create a route table and pass the listener,
certificate-chain path, PEM key path and connection limit to
`https_serve_routes_n`; it owns and closes the listener. For one TLS socket,
use `https_serve_routes_connection` with a request limit to keep HTTP/1.1 or
HTTP/1.0 keep-alive requests on that connection. Pipelining is not supported.
