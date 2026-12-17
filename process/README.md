# process — structured process execution

The normal path is argv-structured (no shell):

- `proc_run(args) -> int` — run, inherit stdio, return folded status
- `proc_capture(args, ref opts) -> ProcResult` — separate `stdout`/`stderr`,
  `status` (exit code, or 128+signal; 127 when the program is not found),
  `truncated` when output exceeded `opts.cap` bytes per stream
- `proc_capture_stdout(args) -> string` — stdout-only convenience
- `proc_run_timeout(args, ms) -> int` — kills on timeout, status 124
- `proc_spawn(args, ref opts) -> Result[int, string]` — start argv in the
  background and return the child pid. `ProcSpawnOptions` carries `cwd`,
  `env` (`"KEY=VALUE"` overrides), `unset` names and file paths for
  `stdin`/`stdout`/`stderr` (empty inherits; empty `stderr` reuses `stdout`
  when set). Linux/macOS use libc/libSystem FFI via target-resolved
  `process_spawn/<target>.sd` and the shared `process_spawn_posix.sd`;
  targets without a spawn backend compile the safe fail-closed declarations
  in `process_spawn.sd` and return `Result.Err` (no raw pointer code).
- `proc_wait(pid) -> int`, `proc_try_wait(pid) -> int` (`-2` while running),
  `proc_wait_timeout(pid, ms) -> int` (`124` on timeout, kills with SIGKILL),
  `proc_kill(pid, signal) -> int`, `proc_terminate(pid) -> int` (SIGTERM),
  `proc_alive(pid) -> bool`
- `proc_which(name) -> string` — PATH lookup (bare names in `proc_run` /
  `proc_capture` / `proc_spawn` are resolved through it automatically; the
  executable bit is not checked because `stat` exposes kinds only)

`ProcOptions` carries `cwd` (child working directory, `""` = inherit) and
`cap` (per-stream byte cap, default 262144). There is deliberately no
timeout option on capture: the runtime capture has no clock, so timeouts
belong to `proc_run_timeout` (inherited streams).

`proc_shell_run` / `proc_shell_capture` are the explicit escape hatch:
they join argv with quoting and run `/bin/sh -c`. Use them only when the
command genuinely needs shell syntax.

Removed in 0.2.0 with no shim: `proc_run_shell`, `proc_capture_shell`,
`proc_status_shell`, `proc_run_quiet`, `proc_run_redirect` and the
library-held last-status global. Internal callers were migrated to the
structured API (diagnostics that used `printf` redirected to stderr now
use `eprintln`).
