# gui_platform

Portable window/surface/input contract for the adaptive UI framework
(`../seed-lang/roadmaps/roadmap-gui-native.md` UI0A/UI2a/UI3).

- `src/gui_platform.sd` — portable declarations; unsupported targets get an
  explicit `Result.Err("no gui_platform backend for this target")`.
- `src/gui_backend_android.sd` — UI7 pure-Seed Android backend over
  `gui_core`/`gui_mobile` (lifecycle/surface queueing, touch/key/IME dispatch,
  `GuiMobileFrame` draining, tap focus/activate semantics, focused IME
  pre-edit and deterministic `gui_core` tree render checksum).
  `tests/gui_backend_android_test.sd` is the headless test; Seed Garden's
  `tests/android_garden_smoke.sd`/`android_garden_gate.sd` run it as a
  standalone `android-arm64` ELF on arm64 emulators and compare the rendered
  PPM bytes with the host. Android arm64 and x86-64 shared libraries carry a
  private Seed arena with `R_AARCH64_RELATIVE`/`R_X86_64_RELATIVE`
  relocations, and Seed Garden's `libseedgardengui.so` +
  `SeedBackendActivity.java` call this backend from JNI/Activity
  (`checksum=174162038`, real tap `touches=1 frame_target=1002`,
  `android_backend_activity_gate.sd`) on both ABIs; the legacy scalar
  `libseedgarden.so`/`MainActivity` bridge remains unchanged.
- `src/gui_backend_ios.sd` — UI7/IOS6 pure-Seed iOS backend over
  `gui_core`/`gui_mobile`: the same lifecycle/surface/touch/key/IME frame
  draining, tap focus/activate, focused IME pre-edit and deterministic tree
  render checksum, plus view safe-area insets (`gui_backend_ios_insets`,
  `safe_width`/`safe_height`). `tests/gui_backend_ios_test.sd` is the
  headless test; Seed Garden's
  `tests/ios_garden_backend_smoke.sd`/`ios_garden_backend_gate.sd` run it as a
  standalone `ios-simulator-arm64` ELF on the simulator and compare the render
  with the host. `ios_garden_lib.sd` exports `seed_garden_backend_render/tap`
  and the app's `SeedGardenBackendView: UIView` hosts this backend through a
  CoreGraphics image and touch callbacks; `ios_garden_uikit_gate.sd` validates
  the installed `SeedGarden.app` on `Seed iOS Test` (`hosted=1`,
  `checksum=174162038`, tap `target=1002`, screenshot). VoiceOver semantics
  and device signing remain open.
- `src/gui_platform/linux.sd` — Linux target override selected by the
  compiler's target-import mechanism; declares scalar `extern fn sgp_*` from
  `libseed_gui_linux.so.1` and maps failures to `Result.Err`.
- `native/linux.c` — X11/Xft/fontconfig shim with optional dynamic PangoCairo
  shaping (`native/linux_text.inc`; shapes bidi/emoji/ligatures through
  cairo-xlib and falls back to Xft/core fonts when Pango is unavailable). It
  owns Xlib types, flattens `XEvent` into scalars and keeps handles opaque
  because the Seed FFI carries at most six integer/pointer arguments, no
  callbacks and no structs by value. `gui_platform_text_width` exposes
  `sgp_text_width` (and `sgpwl_text_width` on Wayland / `sgp_text_width` via
  `sizeWithAttributes:` on macOS) so the shared portable backend can draw
  per-run styles. New `gui_platform_text_run_width` and
  `gui_platform_window_text_run` render family/size/weight/italic/oblique,
  underline/strikethrough, foreground/background colors and scaled
  super/subscript glyphs (2/3 size, minimum 8, baseline shift -size/2 /
  +size/2) through PangoCairo (Linux X11/Wayland) and AppKit
  `NSFont`/`drawAtPoint:` (macOS), with cached `sgp_font_for_run` resolution
  (Menlo/fixed-pitch fallback if the system monospace face transiently
  resolves to nil); `portable_gate.sd` checks exact pixels for
  both block color/vertical runs (including reduced superscript glyph height)
  and font/decoration runs on Linux X11, Wayland and macOS (`PASS: per-run
  foreground/background/vertical text pixels`, `PASS: per-run
  family/size/weight/italic/underline/strike pixels`; `PASS: dynamic styled
  line height pixels` covers a size-24 first line pushing the second line to
  y=42 and a matching >=20 px background in the shared `portable_gate.sd`).
  Dynamic logical line heights `max(16, effective style size)` drive row
  fitting, scrolling, cumulative drawing origins and per-run background
  rectangles; Windows portable runs report unsupported because RichEdit owns
  styled text there.
- `native/linux_text.inc` — shared by `linux.c` and `wayland.c`; loads
  `libpangocairo-1.0.so.0`, `libpango-1.0.so.0` and `libgobject-2.0.so.0`
  with `dlopen`/`dlsym` so PangoCairo shaping is optional at runtime.
- `native/linux_accessibility.inc` — included by `linux.c`; optional GIO
  D-Bus AT-SPI2 provider (`org.a11y.atspi.Accessible/Action/Component/Text/
  EditableText/Application/Socket` plus `/org/a11y/atspi/cache` `Cache`)
  exposing the X11 window tree, role/name/state/actions, masked text/caret/
  selection (up to four non-overlapping ranges), widget-level plus bounded
  per-run text attributes (family/size/weight/style ranges plus
  underline/strikethrough, vertical text-position, foreground/background
  colors) and widget-level layout attributes
  (direction/wrap-mode/justification) with
  `TextAttributesChanged`, queuing button `DoAction` clicks, `EditableText`
  replace edits and real clipboard copy/cut/paste requests into the main event
  loop, and emitting `TextChanged`/`TextCaretMoved`/`TextSelectionChanged`
  object events. Requires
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
  wl_seat pointer/keyboard (xkbcommon keymap), title-targeted control FIFO
  virtual input (`focus`, `pointer`, `resize` by xdg_toplevel title, legacy
  top-window form retained) and data-device clipboard globals;
  `tests/windows_smoke.sd` is the Windows neutral smoke fixture.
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
  `tests/windows_smoke.sd` is the neutral smoke fixture. The legacy UIA
  provider in `sprout_win32.c` accepts bounded `GuiTextStyle` runs through
  `win32_window_accessible_styles` and reports per-run font
  name/size/weight/italic plus underline/strikethrough,
  superscript/subscript and foreground/background color overrides in
  `ITextRangeProvider` (stale runs clear
  on text replacement; mixed ranges return the UIA reserved mixed value,
  unsupported attributes the reserved-not-supported value, uniform
  `Culture`/`UnderlineStyle_None`/`StrikethroughStyle_None` text attributes
  are reported, `FindAttribute` searches the range, custom providers raise
  `IsEnabled` (from `WM_ENABLE`), `Name` (from `WM_SETTEXT`), `IsOffscreen`
  (from `ScrollIntoView` and `WM_SHOWWINDOW`/`ShowWindow`), `HasKeyboardFocus`
  (cached from `WM_SETFOCUS`/`WM_KILLFOCUS`), `ValueIsReadOnly` (from
  `EM_SETREADONLY`), `HelpText` (from tooltip changes) and
  `BoundingRectangle` (from `WM_WINDOWPOSCHANGED`, old/new screen rect arrays)
  property-changed events plus native-edit `TextChanged`/`ValueChanged`/
  `TextSelectionChanged` events from `WM_CHAR`/paste/cut/undo/`WM_SETTEXT`/
  `EM_REPLACESEL`/IME edits and selection changes,
  RichEdit `CHARFORMAT2W` native rendering of style runs (family/size/
  weight/italic/underline/strike/super-sub/fg-bg colors), range units cover
  Character/Format/Word/Line/Paragraph/Page/Document with real per-line
  screen-space `GetBoundingRectangles` geometry from `EM_POSFROMCHAR`/
  `ClientToScreen`, `RangeFromPoint` hit testing via `EM_CHARFROMPOS`,
  viewport-clipped `GetVisibleRanges`, validated `RangeFromChild`,
  `ITextEditProvider` (`GetActiveComposition`/`GetConversionTarget`,
  `Composition`/`CompositionFinalized`/`ConversionTargetChanged` events fed by
  native RichEdit TSF `SES_USECTF` composition observed through
  `ITfTextEditSink`/`ITfContextComposition`/`ITfRangeACP`; legacy `WM_IME_*`
  handling remains only for non-RichEdit controls), plus a native TSF
  candidate-window fixture implementing `ITfCandidateListUIElement`,
  registering through `ITfUIElementMgr`, observing `ITfUIElementSink`, and
  committing a selected candidate into RichEdit, `IItemContainerProvider`
  (`FindItemByProperty`) on list/tab containers, `ILegacyIAccessibleProvider`
  on main/item providers, static-label providers
  and `UIA_LabeledByPropertyId`, mutable/evented `IsRequiredForForm`/
  `IsDataValidForForm`, live StatusBar providers with `LiveSetting=Polite` and
  `LiveRegionChanged` on text updates, tooltip-backed `HelpText`/
  `FullDescription` with change events, provider arrays for `DescribedBy`,
  `Toggle` state sync back into `gui_core`, `ProviderDescription`/
  `IsPeripheral`/`OptimizeForVisualContent` metadata, provider arrays for
  `FlowsTo`/`FlowsFrom`/`ControllerFor`, `AriaRole`/`AriaProperties`,
  text flow/alignment/cap/style attributes, and provider-side
  multi-selection supports up to 4 sorted non-overlapping ranges via
  Select/AddToSelection/RemoveFromSelection and GetSelection arrays, with
  secondary non-primary ranges painted in RichEdit using
  `COLOR_HIGHLIGHT`/`COLOR_HIGHLIGHTTEXT` `CHARFORMAT2W` overrides and restored
  when selection collapses/native input clears it; degenerate multi-selections
  add up to 4 carets (`AddToSelection`/`RemoveFromSelection`), paint secondary
  carets via `EM_POSFROMCHAR`, and apply printable `WM_CHAR`, `WM_IME_CHAR`,
  `WM_PASTE` (CF_UNICODETEXT bounded), Backspace and Delete across all
  selections (replacing/removing non-degenerate ranges, editing adjacent
  chars at carets, collapsing to updated carets; `WM_CUT` no-op on degenerate
  carets), plus 8-level batch undo/redo stacks storing full selection ranges
  and restored through `WM_UNDO`/`EM_UNDO`/`EM_REDO` with text, styles and
  selections; list and
  tab widgets expose SelectionPattern/SelectionItemPattern and item
  InvokePattern, with list extended multi-selection (`LBS_EXTENDEDSEL`,
  `LB_GETSELCOUNT`/`LB_GETSELITEMS`/`LB_SETSEL`, `CanSelectMultiple=true`,
  `win32_list_select_all`/`backend_list_select_all`), item providers, selection
  item/added/invalidated, `IsSelected` property-changed, Invoke and
  StructureChanged event delivery (`ChildAdded` on new item providers,
  `ChildRemoved` with removed item runtime ID, `ChildrenInvalidated` on
  clear, and `win32_list_remove` for both ListBox and tab items) and a
  fragment child tree discoverable through FindAll; LISTBOX
  also exposes vertical/horizontal ScrollPattern with live item/row metrics
  and ScrollItemPattern on items, tabs expose horizontal ScrollPattern over
  native tab scrolling with selection preserved, checkable buttons expose
  TogglePattern with
  public checkable/checked wrappers, item PositionInSet/SizeOfSet,
  offscreen/help/has-focus/password attributes, hidden offscreen state, Toggle
  property-changed/focus-changed plus list/tab selection event delivery,
  splitter ExpandCollapse pattern/events with native-to-`gui_core` splitter
  state sync, selection container `CanSelectMultiple`/`IsSelectionRequired`
  properties, standard UIA bounding-rectangle/process/framework/localized-type/
  dialog/form/data-valid/orientation/item-type/item-status properties, disabled AX
  action gating, resized fragment bounds and external ElementFromPoint
  point-hit).
- `src/gui_platform/macos.sd` + `native/macos.m` — AppKit/Cocoa target override
  with the same `sgp_*` contract plus native NSAccessibility on SGView
  (role/subrole/label/help/value/children/action names and
  `accessibilityPerformPress` queuing a native click; bounded per-run
  `GuiTextStyle` runs are exposed through
  `accessibilityAttributedStringForRange:` font plus underline/strikethrough,
  superscript vertical and foreground/background color attributes and
  `accessibilityStyleRangeForIndex:` range boundaries; styled bounds/hit
  testing uses attributed-run font widths and dynamic per-line heights
  (`sgStyledAttributedStringForRange:`/`sgLineHeightForRange:`/`sgHitInLine:`);
  list/tab item child
  elements (`SGAXListItem`/`AXRow` or `AXRadioButton`, selected state,
  parent/frame) with `accessibilityRows`/`accessibilityRowCount`/
  `accessibilitySelectedChildren` and row-count/layout/selected-children
  notifications from `sgp_window_accessible_items`; also
  selection/read
  interfaces `accessibilitySelectedTextRange`/`accessibilitySelectedText`/
  `accessibilitySelectedTextRanges` (1..4 sorted non-overlapping ranges with
  setter)/`accessibilityNumberOfCharacters`/`accessibilityStringForRange:`/
  `accessibilityRangeForIndex:` with UTF-16 caret selection sync, plus
  visible-character-range, line/range, local/screen bounds/frame,
  RTF-for-range, range-for-position, insertion-point-line and moved/resized
  notifications). Terminal clients place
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
libatspi client including Text/EditableText/Cache, list/tab item child nodes
with Selection reads/mutations/clear/SelectAll multi-selection, shared
`selected_items` model state (`gui_list_select_all`), list-item `activate`
Action and keyboard Up/Down/Enter list navigation/activation, and a real Orca
48.6 session with per-item Down/Up selection speech + Return activation;
Linux AT-SPI exposes clickable checkable/toggle state via
`CHECKABLE`/`CHECKED` states and `StateChanged`, and `GetRelationSet` exports
`labeled_by`/`described_by`/`flows_to`/`controller_for` relations with inverse
pairs, `Component.GrabFocus` queues native focus through the portable backend,
`Component.GetExtents`/`GetPosition`/`Contains`/`GetAccessibleAtPoint` share
screen/window/parent coordinate conversion (including synthetic list-item
bounds and point hit-testing), and
`SetPosition`/`SetSize`/`SetExtents` update widget bounds through the portable
backend, and `ScrollTo`/`ScrollToPoint` scroll text widgets vertically and
horizontally or accept already-visible non-text widgets; Text
`GetCharacterExtents`/`GetRangeExtents`/`GetOffsetAtPoint` use the
coordinate-aware multiline 8x16 text grid with vertical/horizontal scroll
offsets, and `GetBoundedRanges` returns clipped runs for the requested
rectangle; `Text.ScrollSubstringTo`/`ScrollSubstringToPoint` queue line/column scrolling
through the portable backend (including absolute target-point positioning), `Text.GetStringAtOffset` computes
character/word/sentence/line/paragraph ranges, legacy
`GetTextAtOffset`/`Before`/`After` compute real boundary lists, and
`Accessible.GetAttributes`
exports toolkit/id/class/role plus text/status/language attributes; AT-SPI button action routes through
`gui_core_widget_activate` on Linux/macOS portable backends.
macOS NSAccessibility tree/value/press action, virtual list-item multi-selection
sets/rows/notifications and AXPress activation plus per-run
attributed-string/style-range text attributes (bold/italic use stable
`AXFontBold`/`AXFontItalic` keys compatible with the macOS 14 SDK), real CRLF
multi-line drawing,
visible-line bounds/point-hit, styled RTF and scroll/resize reflow, plus
enabled/focused/window/role-description/language/help metadata, focus
notifications and external `setAccessibilityFocused:` focus requests; Windows
UIA per-run font attributes, RichEdit visible-range CRLF offset conversion,
`TextRangeProvider.ScrollIntoView(align_to_top)`, mutable
`LegacyIAccessiblePattern.GetCurrentSelection` arrays and `WindowPattern`
state transitions/property events (including external `ShowWindow` changes)
through the external UIA probes). Wayland exposes the
model-only semantic/IME wrappers without native accessibility; clipboard,
multi-window focus/events/resize and dialogs/picker/resize are implemented
over Wayland protocols and exercised through the headless compositor's
wl_seat pointer/keyboard and title-targeted control FIFO.
The shared Linux/macOS backend includes the bounded terminal surface core
(VT subset, scrollback, styles, terminal key input, mouse drag selection and
Ctrl+Shift+C/V clipboard copy/paste; gate: `gui_gates.sd terminal` on Linux
X11 and macOS AppKit, also run by `gui_gates.sd wayland`) and the
shared editor surface core (gate: `gui_gates.sd editor` on Linux X11 and
macOS AppKit, also run by `gui_gates.sd wayland`). Native IME
composition is covered by the UI5C IBus (Linux) and
NSTextInputClient (macOS) gates plus native RichEdit TSF composition and the
`ITfCandidateListUIElement` candidate-window fixture through
`windows-ime`/`windows-accessibility`; production installed language IME
engines remain untested.
Not covered yet:
further Orca item/tree navigation and remaining text attributes (button,
entry, list-widget focus, Selection reads/mutations/SelectAll multi-selection,
Linux/macOS/Windows list-item activation, Linux Enter activation and Down-key
item-selection speech are delivered; Windows native ListBox now supports
extended multi-selection; portable per-run family/size/weight/italic/
underline/strikethrough/color/background/scaled-super-sub and dynamic styled
line-height pixels are delivered), external VoiceOver/AXObserver
client and remaining
NSAccessibility attributes/actions (macOS list/tab child elements, selected
children, row-count/layout notifications are delivered),
production Wayland compositor packaging/evidence (headless
`linux-sprout-wayland: ok` revalidated), RTF
preview rendering, full terminal wide-cell/font-grid parity beyond the fixed
cell renderer, and full Windows UI Automation integration (open in the
roadmap).
