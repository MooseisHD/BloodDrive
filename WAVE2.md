# DeskDive-Blood wave 2 contracts

Same rules as `ARCHITECTURE.md`: read its Blood cheat sheet first; Rust reference at
`/tmp/opencode/blooddrive`; Blood repo docs at `/tmp/opencode/blood`. One package, no edits to
`package.blood` or files you don't own; report shared-file needs to the lead. Sibling namespaces
need full qualification (`blooddrive.desktop.X` from another `blooddrive.*` file).

## F. `overlay.blood` — namespace `blooddrive.overlay`

Port `src/overlay/` phase-1 core: the HUD's pure domain (layout, anchors, styles, skins,
annotations, plan preview). Native windowing via `pkg/ui` lands behind a service seam.

```blood
@derive(Copy, std.Eq, std.Show)
pub enum HudAnchor { TopCenter, TopLeft, TopRight, BottomCenter, BottomLeft, BottomRight }
@derive(Copy, std.Eq, std.Show)
pub enum HudStyle { Pill, Panel, Compact }
pub struct HudOptions {
    share_annotations: bool, top_offset: u64, scale: Option<f64>, anchor: HudAnchor,
    style: HudStyle, skin: Option<str>, locale: Option<str>, monitor_id: Option<str>,
}
pub fn default_hud_options() -> HudOptions            // mirrors Rust defaults (top offset 18)
@derive(std.Eq, std.Show)
pub struct PillLayout { x: i32, y: i32, width: u32, height: u32, monitor: Rect }
pub fn pill_layout(opts: HudOptions, desktop: Rect, monitor: Rect) -> PillLayout  // pure placement math
@derive(std.Eq, std.Show)
pub enum AnnotationKind { Line, Rect, Text, Arrow }
@derive(std.Eq, std.Show)
pub struct Annotation { id: u64, kind: AnnotationKind, points: Vec<(i32, i32)>, color: u32, label: Option<str> }
pub struct AnnotationLayer { annotations: Vec<Annotation>, next_id: u64 }
//   + add/clear/move helpers returning new layers (immutable style)
pub struct PlanPreview { steps: Vec<str>, highlights: Vec<Rect> }   // Guide-mode preview content
pub fn plan_preview_from_actions(actions: Vec<blooddrive.desktop.Primitive>) -> PlanPreview  // pure: map primitives to step descriptions + highlight rects
pub service Hud {
    fn show(opts: HudOptions) fails { OverlayError };
    fn hide() fails { OverlayError };
    fn update(preview: PlanPreview, annotations: AnnotationLayer) fails { OverlayError };
    fn set_status(status: str) fails { OverlayError };
}
pub enum OverlayError { Unavailable { detail: str }, Layout { detail: str } }
```
Read `src/overlay/mod.rs` + `layout.rs` for the real anchor math and defaults; mirror them.
Tests: pure layout math per anchor/style, `plan_preview_from_actions` for each Primitive kind.
A `pkg/ui`-backed layer is optional this wave; document the seam.

## G. `tui.blood` — namespace `blooddrive.tui`

Port `src/tui/` (ratatui console) as a pure render/state core over `pkg/tui` conventions.
Tabs: Session, Settings, Memory, Credentials, Providers (mirror the Rust `ui_copy.rs` labels).

```blood
@derive(Copy, std.Eq, std.Show)
pub enum Tab { Session, Settings, Memory, Credentials, Providers }
pub fn tab_from_str / tab_to_str
pub struct TuiState { tab: Tab, session_lines: Vec<str>, memory: Vec<str>, providers: Vec<str>, credentials: Vec<str>, settings_lines: Vec<str>, scroll: u64 }
pub fn initial_state(...) -> TuiState
pub fn next_tab(s: TuiState) -> TuiState / prev_tab / cycle helpers
pub fn key_action(key: str) -> Option<TuiCommand>   // map keys: tab/quit/scroll/add/delete/refresh
@derive(std.Eq, std.Show)
pub enum TuiCommand { Quit, ScrollUp, ScrollDown, AddMemory(str), DeleteMemory(u64), Refresh, CycleTab, PrevTab }
pub fn render(state: &TuiState, width: u64, height: u64) -> Vec<str>   // pure: lines of the frame (header, tab bar, body, status line)
pub fn apply(state: TuiState, cmd: TuiCommand) -> TuiState
```
Read `src/tui/` for the real tab set and copy; keep Blood-side rendering pure (lines out) so the
terminal run loop (`pkg/tui` / crossterm-equivalent) stays a thin seam. Tests: tab cycling, key
mapping, render dimensions, apply commands.

## H. `daemon.blood` + `host.blood` — namespaces `blooddrive.daemon`, `blooddrive.host`

Port `src/daemon/` + `src/host/` core: resident daemon with a file-based IPC plane in the runtime
dir (the lead's `main.blood` already writes `run/control` + `run/session.json`; extend, don't
replace). Mirror `IpcRequest`/`IpcResponse` variants used by the CLI: Status, Pause, Resume, Stop,
ResetSession, MemoryRead/Append/Forget/Reload, RecordStart/Stop/Status.

```blood
// host.blood
@derive(std.Eq, std.Show)
pub struct ClientId { id: u64 }
@derive(std.Eq, std.Show)
pub enum PostAction { ... }          // mirror src/host what the CLI/MCP post to a session
pub struct SubmitOptions { ... }     // mirror src/host
pub service IpcHost { fn request(req: blooddrive.daemon.IpcRequest) -> blooddrive.daemon.IpcResponse fails { HostError }; ... }
pub enum HostError { NotRunning, Timeout, Io { detail: str } }
// daemon.blood
@derive(std.Eq, std.Show)
pub enum IpcRequest { StatusCurrent, Pause, Resume, Stop, ResetSession, MemoryRead { profile: Option<str> }, MemoryAppend { profile: Option<str>, entry: str }, MemoryForget { profile: Option<str>, index: u64 }, MemoryReload, RecordStart, RecordStop, RecordStatus }
@derive(std.Eq, std.Show)
pub enum IpcResponse { ... }        // mirror the Rust variants the CLI prints
pub struct DaemonProcess { pid: Option<u64>, started_ns: u64 }
pub fn spawn_ipc_server(...) / spawn_ipc_listeners(...)   // file-based: runtime_dir()/run/requests/*.json + responses
pub struct LocalIpcClient { ... }
pub fn daemon_start() / daemon_stop() / daemon_status() / daemon_logs(tail: u64) -> ...  // CLI-facing
```
Read `src/daemon/mod.rs`, `src/host/mod.rs` for exact variant shapes; keep the wire format JSON
(`std.json`). The daemon loop: watch `run/daemon.json` (pid + state), serve queued requests, write
responses, rotate its log via `blooddrive.logging`. Tests: request/response round-trip on MemFs,
status parsing, memory IPC ops.

## I. `desktop_wayland.blood` — namespace `blooddrive.desktop`

A Wayland layer for the existing `Backend` service, mirroring `src/desktop/wayland/`. FFI over
`libwayland-client` (+ a small C shim `blooddrive_wayland.c` if protocol structs are awkward in
Blood): xdg-output monitors, xdg-shell surface + shm/pipe buffer capture of the compositor output
(or the `zwlr_screenshot_v1`/portal fallback — document the choice), xdg-input or
pointer/key via the zwp variants the Rust backend uses. Register the layer as
`pub layer Wayland: Backend` (needs its extern service); `main` picks it when
`session.Session.Wayland` is detected (lead wires that). If full input injection proves too
deep, ship capture + pointer motion + buttons and document the gap. Tests: layer selection
logic, any pure helpers; a live Wayland test is not required.

## J. `i18n.blood` — namespace `blooddrive.i18n`

Port `src/i18n/`: `Locale` (from_tag/detect_system over LANG/LC_ALL), `MsgKey` enum covering the
CLI/doctor/HUD strings the Rust catalog holds, and catalogs for the shipped locales (en, de, zh-CN,
ja, ko, es, fr, pt-BR — mirror `I18nCatalog::new(locale).text(key)`).

```blood
@derive(Copy, std.Eq, std.Show)
pub enum Locale { En, De, ZhCn, Ja, Ko, Es, Fr, PtBr }
pub fn locale_from_tag(tag: str) -> Option<Locale>
pub fn detect_system() -> Locale needs { std.sys.Env }   // LANG/LC_ALL, fallback En
pub enum MsgKey { ... }                                   // mirror the Rust MsgKey list you port
pub fn text(key: MsgKey, locale: Locale) -> str           // catalog lookup, fallback En
pub struct I18nCatalog { locale: Locale }
pub fn I18nCatalog.new(locale: Locale) -> I18nCatalog / .text(key: MsgKey) -> str
```
Keep catalogs compact (the strings the ported CLI/doctor/HUD actually emit). Tests: tag parsing,
fallback behavior, a few translated strings per locale.

## Wave 3 candidates (spawn after wave 2 integrates)

`desktop/semantic` (AT-SPI), preflight hardening, `surface/`, `recording/`, `shell/`+`subprocess/`,
`private_fs/`, `tray/`, `context/`, `session_events/`, `desktop/macos` + `desktop/win32` backends,
`bench` expansion, config `aliases`/`shell profiles`/v1 migration.
