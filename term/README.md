# term — terminal policy for CLI programs

Thin wrappers over the runtime builtins `isatty`, `term_width`, `eprint`,
`eprintln`, `read_line` and `read_password`:

- `term_is_tty(fd)`, `term_is_interactive()` (stdin is a terminal)
- `term_width_for(fd, fallback)` — terminal width, else `$COLUMNS`, else fallback
- `term_no_color()`, `term_color_enabled(mode, fd)` with modes
  `TERM_COLOR_AUTO` (default: tty and no `NO_COLOR`), `TERM_COLOR_NEVER`,
  `TERM_COLOR_ALWAYS`; `term_color_enabled_for` is the pure core
- `term_eprint` / `term_eprintln` — stderr without/with newline
- `term_prompt_input(question, default)` — linear prompt on stderr;
  returns the default without reading when stdin is not a terminal
- `term_prompt_confirm(question, default)` — `[y/n]` prompt;
  `term_parse_confirmation` is the pure, testable core
- `term_prompt_password(question)` — **noecho**: echo is disabled while
  reading (canonical editing still works), then restored; the runtime
  writes the trailing newline to stderr since Enter itself is not echoed.
  On a pipe there is nothing to echo and it degrades to a line read.

Caveat inherited from the runtime: `read_line` EOF and a blank line both
return `""`, so blank answers always mean "default" here.

`tests/pty_probe.sd` drives a real PTY to prove the secret is not echoed:
build any program calling `term_prompt_password` that prints `pwlen=<n>`
afterwards, then compile and run the probe with the binary path:

```sh
../../seed-lang/.build/seedc tests/pty_probe.sd build/pty_probe && chmod +x build/pty_probe
./build/pty_probe <binary>
```
