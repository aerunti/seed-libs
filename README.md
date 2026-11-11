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
  fs/src/fs.sd         recoverable text write/append, fatal read, lines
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

The first libraries also shape the next compiler slice: functions cannot return
`List[T]` yet, so the output-taking APIs use an explicit `ref out: List[string]`
(`text_lines_into`, `cli_positionals_into`, `fs_read_lines_into`). Recoverable
reading is the other gap: `fs_read_text` still uses the fatal `read_file` until
a `read(f, n)`/`try_read_file` builtin exists.

## Running

```sh
./run-tests.sh
```

It builds `seedc` once with `../seed-core/tools/seedbuild.sh`, then compiles and
runs every test directly (no artifact cache, because the cache key does not yet
include imported files).

## Using a library

```seed
import "../seed-lib/text/src/text.sd";

fn main() {
  let lines = text_lines("a\nb\n");
  print(len(lines));
}
```
