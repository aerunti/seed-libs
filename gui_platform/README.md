# gui_platform

Portable window/surface/input contract for the adaptive UI framework
(`../seed-lang/roadmaps/roadmap-gui-native.md` UI0A/UI2a/UI3).

- `src/gui_platform.sd` — portable declarations; unsupported targets get an
  explicit `Result.Err("no gui_platform backend for this target")`.
- `src/gui_platform/linux.sd` — Linux target override selected by the
  compiler's target-import mechanism; declares scalar `extern fn sgp_*` from
  `libseed_gui_linux.so.1` and maps failures to `Result.Err`.
- `native/linux.c` — X11/Xft/fontconfig shim with optional dynamic PangoCairo
  shaping (`native/linux_text.inc`; shapes bidi/emoji/ligatures through
  cairo-xlib and falls back to Xft/core fonts when Pango is unavailable). It
  owns Xlib types, flattens `XEvent` into scalars and keeps handles opaque
  because the Seed FFI carries at most six integer/pointer arguments, no
  callbacks and no structs by value.
- `native/linux_text.inc` — shared by `linux.c` and `wayland.c`; loads
  `libpangocairo-1.0.so.0`, `libpango-1.0.so.0` and `libgobject-2.0.so.0`
  with `dlopen`/`dlsym` so PangoCairo shaping is optional at runtime.
- `native/linux_accessibility.inc` — included by `linux.c`; optional GIO
  D-Bus AT-SPI2 provider (`org.a11y.atspi.Accessible/Action/Component/Text/
  EditableText/Application/Socket` plus `/org/a11y/atspi/cache` `Cache`)
  exposing the X11 window tree, role/name/state/actions, masked text/caret/
  selection (up to four non-overlapping ranges), widget-level text attributes,
  queuing button `DoAction` clicks, `EditableText` replace edits and real
  clipboard copy/cut/paste requests into the main event loop, and emitting
  `TextChanged`/`TextCaretMoved`/`TextSelectionChanged` object events. Requires
  `gio-2.0` at build/runtime; when no accessibility bus is present it is inert.
- `native/linux_ime.inc` — included by `linux.c`; native IBus client
  (`ibus-1.0`). It auto-detects production IBus sessions from
  `XMODIFIERS=@im=ibus` or `IBUS_ADDRESS` when `SEED_IME` is unset/`auto`,
  while `SEED_IME=ibus` forces it and `SEED_IME=off|none` disables it. Routes
  keys for editable widgets through the active IBus engine and queues bounded
  pre-edit/commit events applied by the shared backend to
  `gui_widget_ime_*` and widget text.
- `src/gui_platform/linux_wayland.sd` + `native/wayland.c` — Wayland client
  backend (wl_compositor + xdg-shell + wl_shm + PangoCairo shaped text + xkbcommon input +
  xdg configure resize + wl_data_device_manager clipboard + modal xdg-shell
  dialogs/folder picker), runtime-selected from `linux.sd` via
  `SEED_GUI_PLATFORM=wayland` (or `WAYLAND_DISPLAY` without `DISPLAY`).
  `tests/wayland_headless.c` is the minimal headless compositor with a real
  wl_seat pointer/keyboard (xkbcommon keymap), control FIFO virtual input and
  data-device clipboard globals; `tests/windows_smoke.sd` is the Windows
  neutral smoke fixture.
- Terminal session APIs: `gui_platform_terminal_start/resize/write/read/status/
  close` provide the UI6 terminal platform-view PTY backend. Linux implements
  `forkpty`/`execvp`/`poll`/`ioctl` in Seed FFI inside `linux.sd` with opaque
  generation handles and UTF-8 chunk reassembly; Windows exports
  `sgp_terminal_*` from `native/windows.c` via dynamic kernel32 ConPTY
  (`CreatePseudoConsole`, `ResizePseudoConsole`, `ClosePseudoConsole`) with
  UTF-8 pending buffering and bounded capacity; macOS exports
  `sgp_terminal_*` from `native/macos.m` using libSystem `forkpty`, `execvp`,
  `poll`, `ioctl(TIOCSWINSZ)`, `waitpid` and shared UTF-8 pending buffers.
  `gui_platform_terminal_start_confined(program, arguments, directory,
  columns, rows, control, capabilities)` is the fail-closed confined variant:
  Linux applies Landlock (`sgp_sandbox_confine`) to the forkpty child before
  `execvp`; macOS runs `macos_sandbox_launcher.sd` (`sandbox_init` Seatbelt
  profile, root/control/program allowlist, `SEED_SANDBOX_LAUNCHER`); Windows
  creates a unique AppContainer profile, grants ACLs on root/control/program
  and ancestor traverse, and assigns the suspended ConPTY child to a Job
  Object (`KILL_ON_JOB_CLOSE`, one active process, `UILIMIT_ALL`) before
  resuming it. `FS_READ=1` allows reading the root, `FS_WRITE=2` adds writing;
  control is read/write for the worker broker and everything outside the
  allowlist is denied by the kernel.
  `gui_platform_path_lstat_kind(path)` reports `-1` missing, `0` regular file,
  `1` directory, `2` symlink/reparse point, `3` other using `lstat` on
  Linux/macOS and `GetFileAttributesW` (`FILE_ATTRIBUTE_REPARSE_POINT`) on
  Windows, so callers can reject symlink ancestors without following them.
  `gui_platform_path_delete_allowed(path)` preflights deletion (POSIX
  `access(W_OK|X_OK)` on the entry and parent for directories, Windows
  read-only attribute plus `CreateFileW(DELETE)`), letting archive upgrade roll
  back before touching a backup tree that cannot be safely removed.
- Styled window painting: `gui_platform_window_fill_rect(platform, window, x,
  y, width, height, rgb)` and `gui_platform_window_text_rgb(platform, window,
  x, y, rgb, text)` pack scalar geometry/color/text into bounded buffers for
  the 6-argument FFI; X11 fills/fonts in `linux.c`, Wayland stores rects and
  per-text colors in `wayland.c`, Windows paints rects and per-line colors in
  `windows.c` WM_PAINT, and macOS SGView stores rects/colored lines in
  `macos.m`.
- `src/gui_platform/windows.sd` + `native/windows.c` — Windows target override.
  `native/windows_text.inc` (included by `windows.c` and `sprout_win32.c`)
  dynamically loads `dwrite.dll`/`d2d1.dll` and lays out bidi/emoji/Arabic
  text through `IDWriteTextFormat`/`IDWriteTextLayout`, drawing with
  `ID2D1DCRenderTarget::DrawTextLayout(...ENABLE_COLOR_FONT)` so font fallback
  and COLR/CPAL color emoji work on the GDI DC. When DirectWrite/Direct2D is
  unavailable it falls back to dynamically loading `usp10.dll`
  (`ScriptItemize`/`ScriptLayout`/`ScriptShape`/`ScriptPlace` plus
  `ExtTextOutW(ETO_GLYPH_INDEX)`) and finally GDI TextOutW/DrawTextW.
  `sgp_text_shaping_available`, `sgp_text_directwrite_available` and
  `sgp_text_width` probe the backends and shaped metrics.
  The GDI shim (`libseed_gui_windows.dll`) implements the neutral contract
  (window/text/pixel/DPI/clipboard/events); the file also encapsulates the
  legacy `sprout_win32.dll` adapter (96 Win32 exports behind
  `gui_platform_win32_*` wrappers) used by Sprout's rich workbench controls.
  `tests/windows_smoke.sd` is the neutral smoke fixture.
- `src/gui_platform/macos.sd` + `native/macos.m` — AppKit/Cocoa target override
  with the same `sgp_*` contract plus native NSAccessibility on SGView
  (role/subrole/label/help/value/children/action names and
  `accessibilityPerformPress` queuing a native click). Terminal clients place
  `libseed_gui_macos.so` on an absolute `DYLD_LIBRARY_PATH` and ad-hoc sign
  arm64 builds. The file deliberately lacks the `.dylib` suffix: the current
  Seed compiler treats a relative extern ending in `.dylib` as a Seed-ABI
  library instead of a C library.

The portable model (handles, widgets, tables, layout, events) lives in
`../gui_core`, not here.

## Build (Linux)

```sh
gcc -O2 -fPIC -shared -Wl,-soname,libseed_gui_linux.so.1 \
  -I/usr/include/freetype2 $(pkg-config --cflags cairo gio-2.0 ibus-1.0) \
  -o libseed_gui_linux.so.1 native/linux.c \
  -lX11 -lXft -lfontconfig $(pkg-config --libs cairo gio-2.0 ibus-1.0) \
  -pthread -ldl
```

Void Linux packages used on the reference host: `libX11-devel`, `libXft-devel`,
`fontconfig-devel`, `freetype-devel`, `libxcb-devel`, `xorgproto`,
`libglib-devel` (`gio-2.0` for AT-SPI), `ibus-devel` (`ibus-1.0` for IME); the
smoke test also needs `Xvfb` and `xdotool`; the accessibility gate also needs
`dbus-run-session` (dbus 1.16.6), the `at-spi2-core` runtime (`libatspi.so.0`,
`libdbus-1.so.3`) and `xclip`; the IME gate needs the `ibus` daemon/engine
runtime; the Wayland target additionally needs
`wayland-devel`, `wayland-protocols`, `libxkbcommon-devel`, `cairo-devel`
(and `wayland-scanner` for the xdg-shell protocol code, plus `wayland-server`
and xkbcommon for the headless compositor).

## Build (macOS)

```sh
clang -O2 -fPIC -dynamiclib -o libseed_gui_macos.so native/macos.m -framework Cocoa
codesign --force --sign - libseed_gui_macos.so
DYLD_LIBRARY_PATH=/absolute/path/to/dir ./gate
```

Apple Silicon requires at least an ad-hoc signature on the executable too.

## Build (Windows)

```sh
gcc -shared -O2 -o libseed_gui_windows.dll native/windows.c -luser32 -lgdi32
```

The neutral smoke `tests/windows_smoke.sd` is compiled with `seed0 compiler/seedc.sd -- tests/windows_smoke.sd windows_smoke.exe windows` and run with the DLL beside the executable.

## Smoke test

`tests/gui_platform_smoke.sd` opens a display, creates a window, fills it,
draws UTF-8 text, reads DPI and a background pixel, then closes. Run it under
Xvfb with the built shim on `LD_LIBRARY_PATH`:

```sh
Xvfb :89 -screen 0 640x480x24 -nolisten tcp &
../../seed-lang/.build/seedc tests/gui_platform_smoke.sd /tmp/gui_platform_smoke
DISPLAY=:89 LD_LIBRARY_PATH=. /tmp/gui_platform_smoke
```

The package is not in `tests/units.txt` because it needs a live display; its
integration evidence is this smoke test plus Sprout's
`seed-apps/sprout/tests/gui_gates.sd gui` (Linux X11 and macOS AppKit,
executed on macos-arm64 and macos-x86-64).

## Current scope

Covered on Linux and macOS: display open/close/flush, DPI, multi-window
create/destroy/show/move/fill/text/title/focus/close-protocol/pixel readback,
next event and event window/x/y/key/char. Linux text uses Xft2/fontconfig
(`sans-12`) with an Xlib core-font fallback; macOS draws with AppKit.
Covered additionally on Linux/macOS: clipboard selection/pasteboard, the four
bounded modal dialogs (input, password, select, quick_open), the modal folder
picker (keyboard navigation, modal X11/AppKit windows), and native
accessibility mapping (Linux AT-SPI provider verified with an external
libatspi client including Text/EditableText/Cache and text/selection events;
macOS NSAccessibility tree/value/press action). Wayland exposes the
model-only semantic/IME wrappers without native accessibility; clipboard and
dialogs/picker/resize are implemented over Wayland protocols and exercised
through the headless compositor's wl_seat pointer/keyboard and control FIFO.
The shared Linux/macOS backend includes the bounded terminal surface core
(VT subset, scrollback, styles, terminal key input, mouse drag selection and
Ctrl+Shift+C/V clipboard copy/paste; gate: `gui_gates.sd terminal` on Linux
X11 and macOS AppKit, also run by `gui_gates.sd wayland`) and the
shared editor surface core (gate: `gui_gates.sd editor` on Linux X11 and
macOS AppKit, also run by `gui_gates.sd wayland`). Native IME
composition is covered by the UI5C IBus (Linux) and
NSTextInputClient (macOS) gates; production language engines remain untested.
Not covered yet:
AT-SPI real Orca sessions/rich per-run attributes, VoiceOver notifications/
external AX client, production Wayland compositor packaging/evidence, RTF
preview rendering, full terminal wide-cell/font-grid parity beyond the fixed
cell renderer, and full Windows UI Automation integration (open in the
roadmap).
