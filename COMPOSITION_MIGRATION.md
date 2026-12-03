# Composition migration — seed-libs

**Status:** draft, tied to `feat/composition-foundations`.
**Base:** `seed-libs` at `c86933d` (`github/main`).
**Spec:** `../seed-lang/docs/COMPOSITION_SPEC.md`.
**Roadmap:** `../seed-lang/docs/COMPOSITION_ROADMAP.md`.

This document defines which libraries adopt the composition primitives, in
which order, and how the migration is measured. It is intentionally not a
rewrite-everything plan.

## 1. Goal

Use the new primitives to remove workarounds, not to make every package
shorter:

- `db` and `json` use `bytes` and nested containers;
- `template`, `http/framework`, `i18n` and `task` use non-capturing function
  references where the current comment says "the language has no function
  values";
- `scan` uses List indexing/element borrows where it can, and stays
  copy-based where a view would be required;
- `text`, `cli`, `fs` share one canonical module instead of local copies;
- `io` uses target-aware imports instead of a copied `io_macos.sd`;
- `sortfield` uses `sort_by`.

The migration MUST NOT rewrite protocol/algorithm packages whose LOC is
dominated by cryptography, parsing or wire formats. Those packages keep their
code and only adopt a new primitive when it removes a real workaround.

## 2. Package classification

### 2.1 Migrate (composition-sensitive)

| Package | Current workaround | Primitive |
|---|---|---|
| `db` | blob as hex string; flat rows; float text | C1, C2, C3, C6 |
| `json` | manual access; copied strings | C1, C2, C3 |
| `template` | no loops/partials; app owns behavior | C8 |
| `http` | app owns routing; no handlers | C8, C3 |
| `i18n` | no middleware hook | C8 |
| `task` | library cannot own the spawn loop | C8 |
| `scan` | manual column scanner; views not storable | C3, C4 (partial) |
| `text` | duplicated helpers; prefix names | C7, C10 |
| `cli` | local `cli_to_int`, `cli_find_byte`, `cli_match_at` | C7, C10 |
| `fs` | local `fs_split_lines`/`fs_join_lines` | C7 |
| `log` | string concatenation; no formatting | C6/std fmt |
| `sortfield` | 40-line insertion sort; `has`+`get`+`set` counter | C9, C10 |
| `dbmesh` | route/CLI dispatch; JSON assembly | C8, C2, C3 |

### 2.2 Freeze during M1-M3 (adopt only target imports or a trivial rename)

| Package | Reason |
|---|---|
| `net` | wire/protocol code; target modules may change import, not logic |
| `io` | target resolver; API stable |
| `web` | crawler over `http`/`net`; depends on their APIs |
| `channel`, `sync`, `mem` | concurrency/arena primitives; function values may help task pools, not the protocol |
| `time` | already thin target wrappers |
| `jwt` | crypto/JSON glue; adapts to `json` API later |
| `guard` | pure predicate library; no composition gap |

### 2.3 Do not rewrite in this track

`crypto`, `asn1`, `bignum`, `rsa`, `ecdsa`, `ed25519`, `x509`, `tls`,
`sqlite`, `postgres`, `postgres_ffi`, `mysql`.

Reasons:

- LOC is dominated by algorithms, protocol state machines and FFI, not by
  missing composition;
- a rewrite risks correctness/security for a <5% LOC gain;
- function values do not make AES, X25519, DER or TLS records shorter.

They may receive mechanical changes (qualified imports, `+=`) when touched, but
no structural rewrite.

## 3. Target API contracts

### 3.1 `text`

One canonical module, qualified as `text`:

```sd
text.contains(s, needle)
text.starts_with(s, prefix)
text.ends_with(s, suffix)
text.find(s, needle)
text.trim(s)
text.lines(s)
text.join(lines, sep)
text.split_once(s, sep)
text.split_all(s, sep)
text.cmp(a, b)
text.to_int(s) -> Option[int]
text.b64_encode/decode
text.hex_encode/decode
```

- Keep the old `text_*` names as thin wrappers for one compatibility window.
- `cli` and `fs` MUST import this module instead of carrying private copies.
- `template`/`framework` may keep a private scanner only if importing `text`
  would create a cycle; otherwise they use `text.find`.

### 3.2 `fmt`

No printf and no varargs. Provide:

- a `Buf` builder (`append_str`, `append_int`, `append_float`, `append_bool`);
- `format2`/`format3`/`format4` for the common shapes, with explicit
  placeholders filled by typed arguments;
- `str(f64)` in the core for the value conversion.

A full format language is out of scope. The goal is to remove repeated
`"label: " + str(x)` chains, not to add a parser.

### 3.3 `bytes`

Add a small codec module for binary protocols:

```sd
bytes.read_u16be/le(b, off)
bytes.read_u32be/le(b, off)
bytes.read_u64be/le(b, off)
bytes.write_u16be/le(ref b, off, v)
bytes.write_u32be/le(ref b, off, v)
bytes.write_u64be/le(ref b, off, v)
bytes.varint_*
```

- All bounds-checked; out-of-range is the usual index error or `false` for the
  `try_` shape.
- `io`, `http`, `db`, `net` use these instead of local `put_u32`/`u64_at`.

### 3.4 `sort`

`sort_by(ref l, cmp)` is the compiler-known intrinsic from C9. Add concrete
wrappers for the common cases:

```sd
sort_ints(ref l)
sort_strings(ref l)
sort_by(ref l, cmp)
```

`sort_by` is stable. A package that needs a different order writes a comparator
function; no closures.

### 3.5 `collections`

Do not add speculative `Set`/`Deque`/`PriorityQueue` in this track. Add only
what a pilot needs. `List` indexing (C3) and `Map` pairs (C4) remove most of the
current boilerplate; a new container needs a real consumer.

### 3.6 `assert`

Add `std/assert.sd` with `assert(cond, msg)`. Do not add a builtin.

## 4. Migration order

1. **Pilot A — `sortfield`:** C9 + C10. Measure the core sort and counter.
2. **Pilot B — `db`:** C1 + C2 + C3 + C6. Remove hex blobs and flat-row math.
3. **Pilot C — `template` / `http/framework`:** C8. Add a handler/callback shape
   where it can be done without capture.
4. **Pilot D — `text`/`cli`/`fs`:** C7 + C10. One text module, qualified names,
   no local copies.
5. **Pilot E — `json`:** C2 + C3. Nested arrays and typed access.
6. **Remaining:** `log`, `i18n`, `scan`, `task`, `dbmesh`.
7. **Freeze:** `net`, `io`, `web`, `channel`, `sync`, `mem`, `time`, `jwt`,
   `guard`.
8. **No rewrite:** the algorithm/protocol list in §2.3.

Each pilot is a separate branch/commit and must pass `run-tests.sh` plus the
package's own test.

## 5. Metrics

For every migrated package, record:

| Metric | How |
|---|---|
| code lines | non-blank/non-comment before/after |
| test lines | before/after |
| workarounds removed | count and file/line |
| compile time | before/after, same host |
| runtime | package benchmark or the existing test timing |
| API break | none / compatibility wrapper / breaking with note |

A package is migrated only if:

- it removes at least one documented workaround; and
- it does not regress correctness; and
- it does not regress runtime >5% on its benchmark; and
- the API remains explainable in the existing docs.

If a package fails, keep the old code and record why. "Migrated" is not a goal.

## 6. Rules

- One package per commit; no cross-package refactor in the same commit.
- Keep the old public names as wrappers for one compatibility window when the
  package is promoted; remove them in a later slice with a changelog entry.
- Do not rename a package or function without a migration note.
- Do not use `unsafe` in a migrated package unless the old code already did.
- Do not change a wire format, crypto parameter or error semantic as part of a
  composition migration.
- Every new helper gets a test and a catalog/README entry.
- `seed.toml` dependencies and `tests/units.txt` are updated in the same slice.

## 7. Test matrix

- Linux x86-64: `./run-tests.sh`; all migrated packages.
- macOS arm64: the recorded library gate; `io` must select its target module
  without the copy-over step.
- Windows: the recorded PowerShell matrix; `sortfield` and the portable
  packages.
- `catalog.json`, `README.md`, `tests/units.txt` agree on the package set.
- `make libs` from `seed-lang` uses the sibling worktree, not the original
  checkout.

## 8. Checklist per migrated package

- [ ] The workaround is named in the commit message and removed.
- [ ] Public API and compatibility wrapper are documented.
- [ ] Positive/negative tests added or updated.
- [ ] `run-tests.sh` green on Linux.
- [ ] macOS/Windows status recorded (run or explicit skip with reason).
- [ ] LOC/compile/runtime numbers recorded.
- [ ] `seed.toml`, `tests/units.txt`, `catalog.json`, `README.md` updated.
- [ ] No algorithm/protocol rewrite hidden in the diff.

## 9. Definition of done

- `sortfield`, `db`, `template`, `http/framework`, `text`, `cli`, `fs` are
  migrated or explicitly rejected with numbers.
- `io` uses target-aware imports and no copied API file.
- `json`/`db` use `bytes`/nested containers where it removes workarounds.
- The algorithm/protocol packages are untouched except mechanical changes.
- The migration record has before/after LOC and test status for every package.
- The original `C:\dev\seed\libs` checkout is untouched.
