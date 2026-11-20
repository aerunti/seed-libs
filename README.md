# seed-lib

Ordinary Seed libraries for the current `seed-core` subset. They exist to be a
**consumer** of the resource and error surfaces: if a library cannot be written
without a language feature, that feature is the next compiler slice.

The reference APIs come from `../../seed-a` (the operational Seed tree), but the
source here targets the smaller `seed-core` subset: free functions, structs,
enums, `List`/`Map[string,int]`/`Buf`/`bytes`, `file`, `Result`/`Option`,
`match` and `?`. No methods, generics, views, or user resources yet.

## Layout

```
seed-lib/
  text/src/text.sd     string helpers (lines, trim, join, split, parse int)
  cli/src/cli.sd       argv scanning (flags, options, positionals)
  fs/src/fs.sd         recoverable text read/write/append, fatal wrappers, lines
  json/src/json.sd     flat JSON DOM (arena), parser and serializer
  */tests/*.sd         self-checking programs, one `ok` line on success
  run-tests.sh         build the compiler from ../seed-core and run the tests
```

Each library is a single self-contained file so a program can import any
subset without duplicate definitions. Functions carry a package prefix
(`text_`, `cli_`, `fs_`).

The `seed.toml` files are package identity placeholders; the compiler resolves
imports textually (`import "../src/fs.sd"`), not through the manifest yet.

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
runs every test directly (the artifact cache does cover the transitive import
closure -- `tests/seedbuild.sh` step 5b/5c in seed-core pins it -- but compiling
directly keeps the test run independent of any cached entry).

## Using a library

```seed
import "../seed-lib/text/src/text.sd";

fn main() {
  let lines = text_lines("a\nb\n");
  print(len(lines));
}
```
