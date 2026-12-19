# gui_native_bridge

Application-facing bounded bridge to native services (UI6 first slice).

- `src/gui_native_bridge.sd` imports the target-resolved
  `seed-libs/gui_platform` contract and exposes:
  - `native_bridge_open() -> Result[int, string]`
  - `native_bridge_close(platform) -> Result[int, string]`
  - `native_bridge_clipboard_get(platform) -> Result[string, string]`
  - `native_bridge_clipboard_set(platform, text) -> Result[int, string]`
  - `native_bridge_pick_folder(platform, title) -> Result[string, string]`
  - `native_bridge_dialog_input/password/select/quick_open(...)` wrappers over
    the bounded `gui_platform` modal dialogs
  - plugin capability boundary: `native_bridge_plugin_register(name, caps)`,
    `native_bridge_plugin_capabilities/plugin_unregister`, and
    `native_bridge_plugin_clipboard_get/set`, `_dialog_*`, `_pick_folder`
    wrappers that check the plugin handle and capability mask before calling
    the bounded service
  - platform-view boundary: `native_bridge_plugin_platform_view_create/move/
    destroy` wrapping native child windows with owner/platform checks and
    bounded size/position limits
  - terminal platform-view embedding: `native_bridge_plugin_terminal_view_create`
    (requires both `PLATFORM_VIEW` and `TERMINAL` capabilities),
    `_terminal_view_feed/readback/input/take_input` with bounded UTF-8 output
    (64 KiB), per-call feed (4 KiB) and input queue (2 KiB). Real PTY/VT
    sessions use `_terminal_view_start/resize/poll/screen/cursor/status/stop`:
    Linux and macOS start a real `forkpty` child through
    `gui_platform_terminal_*`, Windows starts a dynamic ConPTY child, output
    feeds a bounded VT parser (UTF-8 cells, CR/LF/BS/TAB, CSI cursor/erase/
    insert/delete, 200-line history, alternate screen, OSC skip; wide/emoji
    grapheme cells with continuation columns, combining/ZWJ/flag clusters;
    SGR bold/dim/italic/underline/blink/inverse/hidden/strike plus indexed
    and truecolor fg/bg; DECSTBM scroll regions and CSI S/T; selection ranges
    with selected-cell flags and UTF-8 text extraction). The native renderer
    paints per-run SGR backgrounds/foregrounds (default, indexed 16/256,
    truecolor, inverse, hidden, selection inversion via `0x264F78` highlight)
    using `gui_platform_window_fill_rect`/`window_text_rgb`; cell/selection
    repaint updates visible pixels and `_terminal_view_pixel` exposes bounded
    pixel readback. Dedicated underline (`y+15`) and strike (`y+8`) 1px runs
    paint in the resolved foreground, dim blends 50% toward background, and
    blink cells honor `_terminal_view_set_blink_phase(0|1)` (hidden phase
    suppresses text/underline/strike; repaint is deterministic). Input routes
    to the PTY while a session is active; destroy/stop kills and closes the
    session.
  - plugin discovery and policy sandbox: `native_bridge_plugin_policy_add_root/
    root_count`, `_plugin_discover(root_slot)`, `_plugin_review(index)`,
    `_plugin_approve(index, caps)` / `_plugin_deny(index)`, and
    `_plugin_load(index)` / `_plugin_unload(index)`. Only directories under
    explicitly allowlisted existing roots are scanned; packages are
    `<root>/<name>/plugin.manifest` with `name = <package-name>` and
    `capabilities = <comma-separated names>` lines. Unknown keys/capabilities,
    name/directory mismatches, duplicate keys, manifests over 4 KiB, discovery
    over 32 packages or 8 roots, approval wider than the manifest/mask, and
    manifest changes between discovery and load fail closed. Failed discovery
    clears partial state, deny is sticky, and unload revokes the loaded handle
    and destroys its child views. `native_bridge_plugin_install_archive(
    root_slot, archive)` extracts a bounded 512 KiB tar bundle into a fresh
    temporary directory under the allowlisted root, accepts only regular files
    and empty directory entries (32 files/64 KiB per file/256 KiB total),
    validates tar checksums and UTF-8 paths (rejecting absolute, traversal,
    backslash/drive, dot, duplicate and truncated entries), requires a valid
    `plugin.manifest`, refuses overwrite of an installed package and atomically
    renames the package into place (cleaning temporary files on any failure).
    Zstandard-compressed archives are detected by magic and decompressed with
    the in-repo `zstd` decoder before the same bounded tar checks; malformed
    compressed streams fail closed. `native_bridge_plugin_upgrade_archive`
    requires an installed package, swaps via a backup directory with rollback
    on rename failure or backup-cleanup failure, removes the old tree on
    success and cleans temp files on failure. `native_bridge_plugin_remove(root_slot, name)` refuses unknown
    roots/names, missing packages and plugins currently loaded in the bridge,
    then recursively removes the package tree. Package paths are checked with
    `gui_platform_path_lstat_kind` (lstat on Linux/macOS, reparse-point
    attributes on Windows): symlink package targets, symlink archive parents,
    symlinked manifests and symlinked packages during discovery/load are
    refused; recursive remove unlinks symlink entries without following them
    outside the allowlisted root. Upgrade preflights the old tree for symlinks
    and removal permission (`gui_platform_path_delete_allowed`: POSIX
    access/read-only checks, Windows read-only attributes and DELETE access),
    and rolls back to the previous package before deleting anything when the
    backup is unsafe or not removable; an unexpected I/O failure after deletion
    starts still reports backup cleanup failure and leaves the backup behind. The process-isolated capability
    broker `native_bridge_plugin_sandbox_run(program, arguments, allowed_root,
    capabilities, request, timeout_ms)` stages a bounded request/response pair
    in a unique temp directory under the allowlisted root, spawns the worker as
    a separate OS child via the fail-closed `gui_platform_terminal_start_confined`
    spawner, passes it `--root/--capabilities/--request/--response`, enforces
    the timeout by killing the child, parses bounded `OK\n`/`ERR\n` replies
    and always cleans temp files. Kernel confinement is applied by the spawner
    before the worker runs: Linux Landlock in the forkpty child before `execvp`,
    the dedicated Seed Seatbelt launcher (`macos_sandbox_launcher.sd` selected
    via `SEED_SANDBOX_LAUNCHER`) on macOS, and an AppContainer profile with
    root/control/program/ancestor ACLs plus a restricted Job Object in the
    ConPTY spawner on Windows; the Windows spawner records every path whose
    DACL it modified and revokes its unique AppContainer SID with `REVOKE_ACCESS`
    when the session is released (and on every startup failure path), before
    deleting the profile and freeing the SID. Sandbox capability bits are `FS_READ=1`,
    `FS_WRITE=2`, `ALL=3`; the tested worker rejects traversal/absolute/backslash
    paths, denied capabilities and unsupported operations outside the host
    process, and an adversarial `raw_read` path bypasses worker checks to prove
    the kernel denies escaped reads and reads without `FS_READ`.
    `native_bridge_plugin_archive_digest` returns archive SHA-256 hex;
    `native_bridge_plugin_policy_add_digest` pins up to 16 trusted digests and
    `_install_verified_archive`/`_upgrade_verified_archive` refuse archives not
    in the allowlist before extraction. Ed25519 public keys (32 bytes hex,
    up to 16) are pinned with `_policy_add_public_key` and revoked with
    `_policy_remove_public_key` (revocation blocks both archive and worker
    signature checks; re-adding the same key restores trust).
    `_install_signed_archive` and `_upgrade_signed_archive` verify a 64-byte hex
    signature over the raw archive bytes against the trusted keys before
    extraction and reject malformed, tampered or untrusted signatures.
    `_sandbox_run_signed(..., signature_hex)` verifies the worker file bytes
    under the domain prefix `seed-plugin-worker-v1\n` against the same trusted
    keys before spawning the confined child; malformed, wrong-message or
    untrusted-key signatures fail closed without starting a process.
    `_policy_save_keyring(path)` persists trusted keys (`key=`) and digests
    (`digest=`) in a versioned `seed-keyring-v1` text file; `_policy_load_keyring(path)`
    validates version/lines/duplicates/counts and atomically replaces both
    trust lists (empty keyring clears trust; rotation works by loading a new
    keyring), with invalid-version, malformed/duplicate entries failing closed.
    `_policy_load_signed_keyring(path, signature_hex)` verifies an Ed25519
    signature over the domain prefix `seed-plugin-keyring-v1\n` plus the
    keyring bytes against the currently trusted keys before applying it, so
    the old key can sign a rotated keyring authorizing the new key; malformed
    or untrusted signatures fail closed and leave trust unchanged. Keyrings
    carry a monotonic `generation=<n>` line (save writes the current
    generation); signed loads require `generation` strictly greater than the
    accepted generation, so replaying an older signed keyring fails with
    `plugin keyring generation is stale`. `_policy_save_keyring_floor(path)` /
    `_policy_load_keyring_floor(path)` persist the generation watermark (decimal
    text) so a host can preload it at startup after a restart and keep rejecting
    replayed keyrings; loading an older floor never moves the watermark back.
    `_policy_bootstrap_keyring(pinned_key_hex, content, signature_hex)` is the
    initial trust anchor: it is accepted only while the trust store is empty,
    verifies Ed25519 over `seed-plugin-bootstrap-v1\n` + keyring bytes with the
    caller-pinned key, requires a non-empty keyring with a generation strictly
    above the current watermark, and fails closed on malformed pin/signature or
    an already-bootstrapped store. `_policy_receive_signed_keyring(content,
    signature_hex)` runs the same trusted-key signature + monotonic generation
    checks on keyring bytes from any transport (file, network buffer, etc.)
    without touching the filesystem.
    `_plugin_recover(root_slot)` sweeps leftover `.seed-backup-*` directories:
    an intact backup whose package target is missing (interrupted swap) is
    restored by rename, while backups whose target exists are preflight-checked
    (symlink/removable) and removed; a bounded test hook
    (`_plugin_test_backup_delete_limit`) injects a mid-cleanup I/O failure and
    the recovery API completes cleanup without changing the new package.
- Capability mask: `CLIPBOARD_READ=1`, `CLIPBOARD_WRITE=2`, `DIALOGS=4`,
  `PICKER=8`, `PLATFORM_VIEW=16`, `TERMINAL=32` (`ALL=63`); unknown bits,
  duplicate/empty/overlong plugin names, revoked/unknown handles, foreign
  views, non-terminal views and invalid bounds/grids are rejected before
  native calls. Limits: 64 plugins, 128 views, 16384 px max view extent.
- Clipboard text is limited to **4096 bytes** and must be valid UTF-8; invalid
  text or oversized payloads are refused before reaching the native backend.
- Native implementations: X11 CLIPBOARD selection in
  `gui_platform/native/linux.c` (serviced while the platform event loop runs),
  `NSPasteboard` in `gui_platform/native/macos.m`, and Win32 clipboard/dialog/
  picker adapters through `gui_platform/windows.sd`.
- Sprout's Windows backend (`seed_gui_backend/windows.sd`) routes bounded
  dialogs, the folder picker and clipboard through this bridge; public
  `gui_clipboard_get`/`gui_clipboard_set` consume the bridge on Windows and the
  portable Linux/macOS backend. `gui_platform/windows.sd` tracks the created
  Win32 main window as the dialog owner so bridge calls reach the native
  `sprout_win32.dll` adapter.

## Gate

`seed-apps/sprout/tests/gui_gates.sd clipboard` runs on Linux (needs `Xvfb`
and `xclip` when no display is set) and on macOS (uses `pbcopy`/`pbpaste`; sets
a UTF-8 locale). It checks the in-process API/limit tests and a real
cross-process round-trip in both directions. Build the runner from the Seed
workspace root (see its header comment), then:

```sh
/tmp/gui_gates clipboard
/tmp/gui_gates plugins
```

The package is not in `tests/units.txt` because it needs a live display; its
integration evidence is this gate on `linux-x86_64`, `macos-arm64` and
`macos-x86-64`, plus `gui_gates.sd windows-bridge` on an interactive Windows
desktop (`windows-sprout-bridge: ok`): it checks UTF-8/4096-byte clipboard
bounds, opens, cancels and confirms real modal input/password/select/quick
open dialogs and the native folder picker through the test hook
`win32_test_dialog_action`, and runs `tests/plugin_boundary_test.sd` for the
plugin capability/permission and native child platform-view gates, including
terminal platform-view embedding with input/output bounds and discovery/load
policy sandbox cases (malformed/tampered manifests, denied/limited capabilities,
allowlisted roots and unload revocation), plus real PTY/ConPTY sessions,
VT erase/cursor/screen state and session lifecycle (`PASS: plugin terminal
platform-view PTY/VT session, screen state and lifecycle`) plus VT parity
(`PASS: plugin terminal platform-view VT wide/emoji, SGR, scroll-region and
selection parity`) and bounded tar archive installation
(`PASS: plugin archive extraction, traversal/type/checksum/size/install
policy`) and native SGR/selection pixel painting
(`PASS: plugin terminal platform-view native SGR/selection pixel rendering`)
and zstd-compressed/upgrade/remove archive lifecycle
(`PASS: plugin archive zstd compression, atomic upgrade and safe removal`)
and process-isolated broker execution
(`PASS: plugin process-isolated sandbox worker allowlisted file/capability
broker`) and dedicated underline/strike/blink/dim pixels
(`PASS: plugin terminal platform-view underline/strike/blink/dim pixel styles`)
and SHA-256 digest pinning (`PASS: plugin archive SHA-256 digest pinning and
verified install/upgrade`) and Ed25519 signature pinning
(`PASS: plugin archive Ed25519 signature pinning and verified install/upgrade`)
and signed worker verification
(`PASS: plugin worker Ed25519 signature verification before spawn`) and key
revocation (`PASS: plugin policy public key revocation blocks archives and
workers`) and keyring persistence/rotation
(`PASS: plugin keyring persistence and key rotation`,
`PASS: plugin signed keyring distribution and rotation`,
`PASS: plugin keyring pinned bootstrap and signed transport`) and rollback
(`PASS: plugin upgrade rollback restores previous package on commit failure`,
`PASS: plugin backup cleanup failure recovery and interrupted swap restore`) and symlink-safe paths
(`PASS: plugin symlink paths rejected and outside files preserved`) and
kernel-enforced worker confinement
(`PASS: plugin sandbox kernel confinement denies escaped reads`) in the spawner
on Linux, Windows and macOS; Windows also asserts
`PASS: plugin sandbox AppContainer ACLs restored on release` by comparing
`icacls` output before and after a sandbox run. On Linux the same
fixture runs under `Xvfb` via `gui_gates plugins`; on macOS it runs directly
via `gui_gates plugins` (`macos-sprout-plugins: ok` on arm64/x86-64). Windows
runs it under `gui_gates windows-bridge` with the existing
`sprout_process_fixture.c` interactive console child.

Dialogs and picker are modal X11/Wayland/AppKit windows with keyboard
navigation, type-to-filter and mouse row click (the folder picker filters
subdirectories and keeps its fixed "Select this folder"/".." rows). Platform
view embedding is a bounded native child-window boundary; plugin packages are
directories with a manifest under allowlisted roots; bounded tar archive
installation, zstd compression, atomic upgrade and safe removal are
available; the broker isolates capability execution in an OS child process
with kernel confinement applied by the spawner on Linux (Landlock), macOS
(Seatbelt launcher) and Windows (AppContainer/ACL/Job Object), plus Ed25519
signed archives, signed worker binaries, in-process key revocation,
symlink-safe package paths/tree cleanup, preflight upgrade rollback and
Windows AppContainer ACL cleanup on release; persistent key
distribution/rotation and unexpected mid-delete I/O recovery remain outside
this bridge; blink animation is driven by explicit phase calls rather than an
internal timer.
