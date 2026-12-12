# cli — declarative CLI schema

One registration drives parsing, validation, `--help`/`--version` text and
shell completion. Dispatch is by integer handler id (the language has no
function values): the app registers commands with ids and `match`es on
`CliParsed.handler_id` itself.

```seed
import "cli/src/cli.sd";

fn main() {
  let app = cli_app_new("tool", "Build the thing", "1.0");
  let _ = cli_add_bool(ref app, "v", "verbose", "More diagnostics");
  let _ = cli_add_text(ref app, "o", "output", "PATH", "Output path", "out.txt");
  let _ = cli_add_command(ref app, "build", "b", "Build the project", 1, CLI_ROOT_PARENT);
  let _ = cli_cmd_add_bool(ref app, 1, "r", "release", "Optimised build");
  let _ = cli_add_positional(ref app, "FILE", CLI_KIND_TEXT, true, "");

  let p = cli_parse(ref app, args());
  if len(p.error) > 0 {
    eprintln(p.error);
    eprintln("usage: tool [--verbose] [--output PATH] <FILE> [COMMAND]");
    exit(2);
  }
  if cli_parsed_is_help(ref p) {
    print(cli_help_text(ref app, 80, p.help_handler));
    exit(0);
  }
  if cli_parsed_is_version(ref p) {
    print(cli_version_text(ref app));
    exit(0);
  }
  if p.handler_id == 1 && cli_parsed_bool(ref p, "release") {
    print("release build");
  }
  exit(0);
}
```

## Contract

- **Exit codes:** `0` success (incl. `--help`/`--version`), `1` runtime
  error, `2` usage error. The library produces the messages; the app owns
  printing and exiting.
- **Streams:** results to stdout (`print`), diagnostics to stderr
  (`eprintln`). Help text is a plain string — print it to stdout.
- **Errors ride in `CliParsed.error`** (`""` = success). This dialect
  rejects `Result[CliParsed, string]` (structs holding lists are not valid
  enum payloads), so parse failures are in-band by design.
- **Accepted forms:** `--name=value`, `--name value`, `-n value`, `-nvalue`,
  `-n=value`, combined bools `-abc`, `--` terminator, options interspersed
  with positionals. Unknown options/commands, missing values, duplicated
  value options, bad ints/ranges/choices and missing required arguments
  are errors — nothing is silently ignored.
- **Subcommands:** register with a parent handler id
  (`CLI_ROOT_PARENT` at top level); a token matching a child name/alias
  descends, otherwise it is a positional if the level defines positional
  specs, else an `unknown command` error. Root options stay visible in
  subcommands; command options shadow same-named root options.
- **Completion:** `cli_completion_bash/zsh/fish(ref app)` render static
  scripts from the same schema. Register a `completion <shell>` subcommand
  in the app that prints the matching script.
- **No compatibility shim:** the former scan helpers (`cli_has`,
  `cli_value`, …) were removed in 0.2.0. This package is pre-1.0; migrate
  callers to the schema.

## Examples

`examples/` holds runnable references: `minimal.sd` (one command + the
`completion` pattern), `subcommands.sd` (aliases, per-command options,
nested `admin user add`), `prompt_process.sd` (confirm + noecho password
via `term`, structured capture via `process`), and `testing.sd` (pure
parse assertions, the pattern `tests/cli_test.sd` follows at scale).

## Limits

No cap on options/commands/positionals (lists grow). Token length is
bounded only by argv itself. Width `<= 0` in `cli_help_text` disables
wrapping.
