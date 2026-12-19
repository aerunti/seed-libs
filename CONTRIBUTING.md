# Contributing to seed-libs

Thanks for helping with the Seed libraries. This repository holds ordinary
libraries built on the `seed-lang` subset: text, CLI, filesystem, JSON, network,
HTTP/TLS, crypto, ASN.1/X.509, concurrency and the starter consumers. The
compiler and language live in the sibling
[`seed-lang`](https://github.com/aerunti/seed-lang) repository.

The tree exists to be a **consumer** of the language. If a library cannot be
written without a language feature, that feature is the next compiler slice -
not a reason to add a name to the language surface here.

**Contribution license.** Every contribution is offered under the
[MIT License](LICENSE). By submitting code, tests, documentation, a patch or any
other material, you confirm that you have the right to license it under MIT.
You keep your copyright; no separate CLA is used. See [Licensing](#licensing)
for the sign-off and third-party rules.

## Scope

- A package belongs here when it is a general-purpose Seed library with a real
  consumer.
- `seed-libs` must not add language names. Target ABI names stay in
  `seed-lang/spec/target-abi.txt`.
- Applications, sites and agents belong in `seed-apps`, not here.
- Local path dependencies are the current boundary. There is no registry,
  package publication or install script execution.
- A package is portable only when its tests pass on that target. A successful
  compile is not a support claim.
- New packages are frozen by default: a package needs a named real consumer
  and an integration test that exercises it end to end. Thin wrappers around
  one or two builtins belong in the nearest existing package, not in a new
  directory (this is how `time`, `math`, `secure_random` and `net_linux`
  were folded into `datetime`, `format`, `password` and `net`).

Read [README.md](README.md) and the language side's
[platform contract](https://github.com/aerunti/seed-lang/blob/main/docs/PLATFORMS.md)
before adding a package or a platform adapter.

## Package layout

```text
<pkg>/
  seed.toml
  src/<pkg>.sd
  tests/<pkg>_test.sd
```

- Each package is a single self-contained Seed file so a caller can import the
  subset it needs without duplicate definitions.
- Public functions carry the package prefix (`text_`, `cli_`, `fs_`, ...).
- A test is a self-checking program that prints exactly `ok` on success.
- Add the package name to `tests/units.txt`. The Linux, macOS and Windows
  runners share that list.
- Keep package-specific integration tests under `<pkg>/tests/`. Shell
  integration suites are Linux/macOS; the Windows runner reports them as
  skipped and names the gap.

## Development setup

The language checkout is expected at `../seed-lang` (or set `SEED_LANG`). The
compiler and toolchain are documented in
[`seed-lang/BUILDING.md`](https://github.com/aerunti/seed-lang/blob/main/BUILDING.md).

Linux and macOS (compile the Seed runner once, then run it):

```sh
../seed-lang/.build/seedc run-tests.sd run-tests
./run-tests
```

Windows (compile the Seed runner once with the native compiler, then run it):

```powershell
..\seed-lang\build\seedc.exe run-tests-windows.sd run-tests-windows.exe windows
.\run-tests-windows.exe
```

Useful options:

```powershell
.\run-tests-windows.exe --package text,cli,fs
.\run-tests-windows.exe --seedc ..\seed-lang\build\seedc.exe
```

The Windows runner skips Linux-only packages (`io`, `sync`, `channel`, `task`,
`mem`) and the opt-in gaps: `process` and `build` drive `/bin/sh`, and
`tls`, `rsa`, `ecdsa` and `log` are compiler/runtime gaps. The current
portable run reports pass=40 fail=0. Those gaps are tracked in the README and
must be closed with evidence, not hidden by a skip.

## Making a change

1. Branch from `main`. Keep one logical change per pull request.
2. Use the existing commit style:
   `type(scope): imperative summary`, for example
   `fix(channel): drain every queued eventfd record`.
3. Add or update the package test. A new function or a new failure path needs
   a case that would fail without it.
4. Keep the public API and the README support table in sync.
5. State the platforms you tested and the exact command. Do not claim a target
   from a compile-only run.
6. Prefer a portable API with a documented refusal or fallback over leaking a
   Linux errno, a syscall number or a Windows error code into the language.
7. Do not add a language or target name, a generator, a build-time download or
   a script that runs at install time.
8. For crypto and TLS, state the security property and the limitation. A
   verification path is not a signing path; a table-driven AES is not
   constant-time; a parser that reports failure is not a chain builder.

The smallest useful gate while iterating is the package test. Before a pull
request, run the full suite on at least the reference platform and on any
platform whose adapter you touched.

## Adding a package

A new package needs:

- a real consumer or a concrete failing program;
- a package name and a `seed.toml`;
- the unit test in `tests/units.txt`;
- a README row with its status (`starter`, `experimental`, `specialized`);
- the platform limits and the refusal behavior;
- an integration test when the package owns sockets, files, TLS or a process
  boundary.

Open an issue first if the package would require a new compiler or target
feature. The language side decides that; this repository does not grow the
language budget.

## Pull requests

A pull request should answer:

- What package or adapter changes, and why?
- Which consumer drives it?
- Which platforms and commands were run, with results?
- What is the API, compatibility and platform impact?
- Which tests and README rows changed?

Use the pull-request template. A maintainer may ask for a smaller change, a
negative case, a platform run or a security note before merging.

## Style

- Follow the Seed style and the surrounding package conventions.
- Keep comments about **why** the code is shaped that way, especially around
  ownership, buffers, timeouts and error mapping.
- Avoid dead code and experimental branches in a package. Put a probe under
  `tests/` only if it is maintained and named.
- Do not add a dependency that the consumer does not use.

## Licensing

As stated above, all contributions are offered under the [MIT
License](LICENSE). Sign off commits with `git commit -s` to record the
Developer Certificate of Origin. Do not paste code from another project unless
its license is compatible with MIT and the source is credited. Do not add
vendored binaries. If you cannot license the material under MIT, do not submit
it.

## Code of conduct

Participation is covered by [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md). Report
unacceptable behavior privately to the maintainers.

## Security

Do not open a public issue for a vulnerability. Follow
[SECURITY.md](SECURITY.md) and use a private report. Packages that parse
untrusted bytes, verify signatures, terminate TLS or serve HTTP are in scope.

## AI-assisted contributions

AI tools are allowed. The human submitter remains responsible for the change,
its tests and its license provenance. If a contribution is substantially
generated by an AI tool, say so in the pull request and verify it against the
runner rather than assuming it is correct.

## Scripting standard: Seed, not `.sh`/`.py`

This repository follows the workspace standard in `../AGENTS.md` and
`../COLLABORATING.md`: **avoid `.sh` and `.py` scripts**. Write tools,
fixtures and test glue as Seed `.sd` scripts using `seed`/`seedc` and
`seed-libs` (`process`, `fs`, `text`, `json`, `testkit`, ...). Do not add new
`.sh`/`.py` files; convert existing ones when touching them and update all
callers and documentation. Only `seed-lang/tools/install.sh` is a bootstrap
exception; legacy `seed-bench/devtime/` scratch is outside the migration.
Rationale: portability across supported targets and exercising Seed itself in
more real scenarios. Avoid replacing scripts with wrappers around `/bin/sh -c`
or `python3 -c`; use argv-structured `process` APIs.
