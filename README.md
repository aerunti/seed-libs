# seed-lib

Ordinary Seed libraries for the current `seed-core` subset. They exist to be a
**consumer** of the resource and error surfaces: if a library cannot be written
without a language feature, that feature is the next compiler slice.

Some API shapes were inspired by the operational Seed tree in `seed-a`; it is
not a build or runtime dependency, and its roadmaps are only a source of ideas.
The source here targets the smaller `seed-core` subset: free functions,
structs, enums, `List`/`Map[string,int]`/`Buf`/`bytes`, `file`,
`Result`/`Option`, `match` and `?`.

## Layout

```
seed-lib/
  text/src/text.sd     string helpers (lines, trim, join, split, parse int)
  cli/src/cli.sd       argv scanning (flags, options, positionals)
  fs/src/fs.sd         recoverable text read/write/append, fatal wrappers, lines
  json/src/json.sd     flat JSON DOM (arena), parser and serializer
  net/src/net.sd       IPv4 parsing and bounded DNS A lookup
  http/src/http.sd     bounded HTTP/1.x client, server and response builder
  web/src/web.sd       bounded same-host crawler for origin-relative links
  */tests/*.sd         self-checking programs, one `ok` line on success
  run-tests.sh         build the compiler from ../seed-core and run the tests
```

Each library is a single self-contained file so a program can import any
subset without duplicate definitions. Functions carry a package prefix
(`text_`, `cli_`, `fs_`).

The compiler resolves source imports textually; `seed.toml` declares local
source trees for the installed project build. The three starter packages are
tested together by the real `sortfield` consumer.

The web packages are explicitly experimental. `net_try_read(f, n)` returns
read failures as `Result` and caps a read at 1 MiB. `net_ipv4_parse` returns an
IPv4 address as a network-order integer; fill `buffer(4)` with
`net_ipv4_octet(address, i)` before calling `net_listen` or `net_connect`.
`net_dns_ipv4(name, resolver, port)` queries one explicitly supplied IPv4 DNS
resolver for an A record. DNS lookup uses one bounded UDP exchange; it does not
read system resolver configuration, follow CNAME chains, or support IPv6. The
Core `net_udp_exchange` primitive limits datagram size and waits at most two
seconds for a response.
`http_read_request` and `http_read_response` accumulate socket reads up to the
declared `Content-Length`; `http_get_ipv4` makes a one-shot GET to a numeric
IPv4 address, while `http_get_host` resolves an A record through the supplied
DNS server first. `http_routes()` creates a route table,
`http_routes_add` registers exact-path GET responses, and
`http_serve_routes_once` handles one accepted connection. Duplicate paths use
the last registered body. `http_serve_text_once` is the single-route shortcut;
`http_serve_static_text_once` serves plain text files beneath a root directory
with traversal checks. `web_crawl_host` resolves an A record before starting
the bounded same-host crawler and returns DNS failures as a `Result`.
Applications provide the accept loop. The subset rejects chunked encoding and
pipelining; socket write failures remain fatal.
TLS, general middleware and browser automation are not implemented.

## Starter libraries and support

| Package | Use | Status |
|---|---|---|
| `text` | byte-based search, trimming, splitting, lines and integer parsing | starter |
| `cli` | argv flags, option values, positionals and usage text | starter; schema-free |
| `fs` | recoverable text I/O, lines and scope-owned output files | starter |
| `scan` | allocation-free scans over borrowed byte views | specialized |
| `json` | flat JSON DOM and serializer | experimental; malformed input is fatal |
| `net` | IPv4 parsing, octet access and bounded DNS A lookup | starter; IPv4 only, explicit resolver |
| `http` | bounded HTTP/1.0/1.1 parser, text server, static files and IPv4/hostname GET clients | experimental; no chunked encoding or TLS |
| `web` | bounded breadth-first crawl over numeric IPv4 and quoted local links | experimental; max 64 pages, no TLS/JavaScript |

Current platform support is the `seed-core` target: static x86-64 Linux. The
other platforms have not been validated here.

## What the libraries already found

Writing `fs` and the tests surfaced two `seed-core` bugs, both fixed in the
compiler:

- a `let` copy of an enum copied only `$tag`, so `Some(v)`/`Ok(v)` lost the
  payload;
- a `return` of another function's enum did the same.

They also drove `List` returns: `text_lines`, `text_split_once`,
`cli_positionals` and `fs_read_lines` return `List[string]` naturally, and the
compiler now gives the callee's descriptor to the caller's let.

`len` of a `List` field reached through a struct `ref` used to read the address
of the ref slot instead of the pointed-to descriptor and report a stale length;
`json` exposed it and it is fixed in `seed-core` (`list_field_len_ref`
intersection test). A `ref List` parameter itself is sound. The parser still
buffers each container's member indices, because a flat DOM needs each
container's member region contiguous and a child writing into the shared array
would interleave with its parent.

The JSON DOM is flat (`List[JsonNode]` plus string/member arrays, `ref` readers)
because a recursive value enum would copy the subtree at every pass; see the
comment at the top of `json/src/json.sd`. `json_parse_into` is the API; malformed
input dies for now, and a `Result` form is a later slice.

They also drove `try_read_file`, List payloads and user resources:
`fs_try_read_text` is the recoverable read, `fs_try_read_lines` returns
`Result[List[string], string]`, and `FsOut` is a scope-owned output file whose
generated drop closes it (`fs_out_open`/`fs_out_write`). `fs_read_text` and
`fs_read_lines` remain fatal convenience wrappers.

## Running

```sh
./run-tests.sh
```

It builds `seedc` once with `../seed-core/tools/seedbuild.sh`, then compiles and
runs every test directly, installs the toolchain into a temporary prefix, and
builds, checks, tests and runs `sortfield` with `text`, `cli` and `fs` declared
as local dependencies. The artifact cache does cover the transitive import
closure -- `tests/seedbuild.sh` step 5b/5c in seed-core pins it -- but compiling
the individual tests directly keeps that part independent of cached entries.

## Using a library

```seed
import "../seed-lib/text/src/text.sd";

fn main() {
  let lines = text_lines("a\nb\n");
  print(len(lines));
}
```
