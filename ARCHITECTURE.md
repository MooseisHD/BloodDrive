# DeskDive-Blood architecture & module contracts

Port of [lymvista/DeskDive](https://github.com/lymvista/blooddrive) (Rust, ~208K LOC) to Blood.
Rust reference clone: `/tmp/opencode/blooddrive`. Blood repo (std + pkg docs): `/tmp/opencode/blood`.

**Lead dev owns integration.** Each workstream owns exactly the files listed below; do not edit
other files (especially `package.blood` — deps are pre-added: http, toml, image, mcp, audio).
If you need a new dependency or a change to a shared type, finish your module anyway and report
the need in your final message.

## Blood syntax cheat sheet (hard-won; obey exactly)

```blood
// Signatures: needs BEFORE fails. No trailing semicolons. One statement per line.
pub fn name(a: T, b: U) -> Ret needs { Svc } fails { Err } { body }

// No `as` casts: x.to_i32() / .to_u32() / .to_u64() / .to_f64()
// No `let mut`: locals are mutable until borrowed -> `x = expr` reassigns.
// Untyped literals need a source of type: annotate the binding or suffix:
//   let n: u64 = 5    ...    [0xffe1u64, 0xffe3]
// Unit functions: last expression must be unit; discard with `let _ = expr`.

// Strings: interpolate "$name" / "${expr}" / "$$" for a literal dollar. NO `+` on str:
//   use s.push(t), std.text.join(xs, sep), or std.bytes.Bytes + push_str + .to_str() ?? ""
// str methods: .trim() .len() .split(s)->Vec<str> .lines() .contains .starts_with .byte(u64)->u8
//   .find(s)->u64 fails { NotFound } (wrap: `t.find("=") catch { _ => std.u64.MAX }`)
//   s[a..b] slice; str is owned (no .to_owned(); duplicate with .clone()).
// Views borrowed in a loop that escape (return/store) need .clone().

// Enums: pub enum E { A, B { field: T } }
//   construct .B { field: v };   pattern `if x is .B { field: f }` (binding scoped to the block)
//   let .Some(v) = x else { return/fail/continue }   // else must diverge
//   match is exhaustive; `_ =>` wildcard; guards `if cond` allowed.

// Errors: fail MyError.Variant { .. };  fails-functions return bare success values.
//   propagate f()?   default f() ?? v   handle f() catch { E.Variant { f } => v, e => ... }
//   inside `test "..." {}` a bare `?` needs no fails row.

// Closures: { x => expr }  or with return type (parenthesized params REQUIRED):
//   { (x) -> bool => ... }   { (a, b) -> R => ... }
// Vec: Vec.new<T>() / Vec.filled<T>(n, v) / [] literal coerces; .push .get(i)->Option .get_cloned
//   .len() .is_empty() .filter { (e) -> bool => ... } .sort() .slice(a,b) .contains(x)

// Ownership at calls: f(v) borrows, f(mut v) exclusive, f(move v) takes ownership.

// Services + layers (the testability pattern):
pub service Greeter { fn greet(who: str) -> str fails { GreetError }; }   // semicolons in decls
pub layer Loud: Greeter { fn greet(who: str) -> str { "HELLO $who" } }
pub layer Quiet: Greeter needs { std.sys.Env } { fn greet(who: str) -> str { ... } }
// consume:  fn f() -> ... needs { Greeter } { Greeter.greet("x") }
// provide:  provide { Loud } { f() }

// Extern services (C FFI; manifest already declares ffi: Ffi { symbols, linux: Link }):
extern service X { fn c_open(name: Option<std.ffi.CStr>) -> Option<std.ffi.MutPtr<u8>> = "c_open"; }
//   Option<std.ffi.CStr> = nullable const char*;  c"lit" = static CStr
//   mut out: i32 param = C int* out-param;   mut buf: [u8] param = C (unsigned char*, size_t)
//   std.ffi.MutPtr<T> = T*;  .raw/.null/.is_null need no Unsafe

// Loops: for x in xs / for i in 0..n / 1..=n / loop (i: u64 = 0) { ... continue(i+1) ... break v }
// for (k, v) in vec_of_pairs; tuples accessed .0/.1; if/else is an expression.

// Namespaces: top-level names (std.*, toml.*, http.*) resolve from anywhere, but SIBLING
// blooddrive.* namespaces do NOT resolve relatively — from `blooddrive.control` write
// `blooddrive.desktop.Rect`, not `desktop.Rect` (the compiler suggests the full name).

// Structs: @derive(Copy, std.Eq, std.Show) pub struct S { field: T }
//   update syntax S { field: v, ..old }; field defaults allowed; generics pub struct S<T>.
// Derives seen working: Copy, std.Eq, std.Show, std.Ord, std.Hash, std.Json.

// std essentials: std.num.parse_u64(s) fails { Malformed, Overflow}; std.text.join/show/ascii_lower_str;
//   std.bytes.Bytes.new() + .push_str + .to_str(); std.json @derive(std.Json) + encode/decode;
//   std.sys.Fs.read_text(s) fails { IoError, Malformed} / .exists(s)->bool fails { IoError} / .make_dir_all(s)
//   std.sys.write_text(path, content); std.sys.Stdio.write_out(s) fails { IoError}; std.sys.Env.var(s)->Option<str>;
//   std.perf.now_ns() for timing; std.time for clocks/dates; std.path.parent(s) fails { NotFound } -> str.
// CLI: @derive(cli.Command) on struct/enum; @cli.Command(short: "n", help: "...", default: "1", positional: true);
//   cli.parse<T>(std.os.args())?; cli.report(err).

// Tests: inline `test "name" { ... }` or sibling `foo_tests.blood`. `provide { Layer } { ... }`.
```

## Landed modules (frozen — build against these, don't edit)

- `desktop.blood` (namespace `blooddrive.desktop`): `Rect{x,y: i32, width,height: u32}`, `NormPoint{x,y: f64}`,
  `MonitorInfo{id,bounds,scale_factor,primary}`, `PointerState{x,y: i32,left,right: bool}`,
  `WindowInfo{id,title: str,app: Option<str>,bounds: Option<Rect>}`, `MouseButton{Left,Right,Middle}`,
  `Primitive{Move{point},Click{point,button,count: u8},Press{button},Release{button},Drag{from,to,button},Scroll{target,delta: i32},Key{chord: Vec<str>},Text{text}}`,
  `InputSource{Physical,Synthetic,ExternalInjected}`, `InputKind{Motion{dx,dy},Button{button,pressed,on_overlay},Scroll{delta},Key{key,pressed}}`,
  `InputEvent{source,kind}`, `Frame{bounds: Rect,pixels: Vec<u8>}` (RGBA8 tight), `CaptureRequest{monitor_id: Option<str>,max_size: Option<(u32,u32)>,full_desktop: bool}`,
  `Receipt{observation_id: u64}`, `DesktopError{Unavailable{detail},StaleObservation{observation_id},InvalidInput{detail},Cancelled,Backend{detail}}`,
  `Capabilities{capture,input_injection,physical_input_monitoring,keyboard_confirmation: bool}`,
  `service Backend { name() -> str; capabilities() -> Capabilities; monitors() -> Vec<MonitorInfo> fails { DesktopError }; capture(bounds: Rect) -> Frame fails { DesktopError }; move_to(x: i32, y: i32); button(button: MouseButton, pressed: bool); key(key: str, pressed: bool); type_text(text: str); wheel(delta: i32); release_all_inputs(); pointer() -> Option<PointerState>; foreground_window() -> Option<WindowInfo> }` (all input methods `fails { DesktopError }`),
  layers `X11` (needs X11Sys FFI) and `Fake`, helpers `rect_contains`, `rect_union`, `norm_point_valid`, `norm_to_pixel(p, bounds) -> (i32,i32)`, `norm_from_pixel(x,y,bounds) -> NormPoint`, `capture_bounds(req, monitors) -> Rect`, `default_headless_rect() -> Rect`.
- `config.blood` (namespace `blooddrive.config`): `ProviderConfig{kind: str, endpoint/model/api_key_env/credential_name: Option<str>, thinking: Option<bool>, timeout_secs: Option<u64>, vision_max_edge: Option<u32>}`,
  `RoleRoute{provider: str, model: Option<str>}`, `RoleRoutes{prompt_target: str, speech/brain/decide/motor/verify: RoleRoute}`,
  `ControlSettings{task_kind: str, model_timeout_secs/max_task_responses/max_task_secs/visible_reply_bytes: Option<u64>, monitor_id: Option<str>, default_capture_source: str}`,
  `UiSettings{locale/hud_anchor/hud_style/skin: Option<str>, hud_scale: Option<f64>, share_annotations: Option<bool>, hud_monitor: Option<str>}`,
  `BlockedRegion{display: str,x,y: i32,width,height: u32}`, `AppConfig{version: Option<u64>, providers: Vec<(str, ProviderConfig)>, routing: RoleRoutes, control: ControlSettings, ui: UiSettings, blocked_apps/private_apps: Vec<str>, blocked_regions: Vec<BlockedRegion>}`,
  `ConfigError{Missing{key},InvalidValue{key,detail},Parse{detail},Io{detail}}`,
  `default_config()`, `decode_config(doc)`, `load_config_file(path)`, `load_config(path: Option<str>)`, `encode_config(cfg) -> str`, `save_config(path, cfg)`, `config_dir() -> Option<str>`, `default_config_path() -> Option<str>`.
- `credentials.blood` (namespace `blooddrive.config`): `parse_key_value_lines`, `encode_key_value_lines`, `env_file_path(dir)`, `credentials_file_path(dir)`, `memory_file_path(dir)`, `load_env_file(dir)`, `load_credentials(dir)`, `save_credentials(dir, entries)`, `set_credential(dir, name, secret)`, `remove_credential(dir, name) -> bool`, `resolve_provider_key(provider_kind_model: str, api_key_env: Option<str>, credential_name: Option<str>, dir: Option<str>) -> Option<str>`, `load_memory(dir) -> Vec<str>`, `save_memory(dir, entries)`.

## Workstream contracts

### A. `models.blood` — namespace `blooddrive.models` (agent 1)
Mirror Rust `src/models/` phase-1 core. Export exactly:
```blood
@derive(std.Eq, std.Show)
pub enum ModelError {
    NoProvider { role: str }, MissingCredential { provider: str },
    Http { detail: str }, BadResponse { detail: str }, Timeout { role: str }, Unsupported { kind: str },
}
pub enum BrainContent { Text { text: str }, ImagePng { bytes: Vec<u8> } }   // ImagePng -> data URL
pub struct BrainMessage { role: str, content: Vec<BrainContent> }           // role: "system"|"user"|"assistant"
pub struct BrainReply { text: str, model: str, prompt_tokens: u64, completion_tokens: u64 }
pub struct ResolvedProvider { name: str, kind: str, endpoint: Option<str>, model: str, api_key: Option<str>, thinking: bool, timeout_secs: Option<u64>, vision_max_edge: Option<u32> }
pub struct ModelBundle { brain: ResolvedProvider, decide: ResolvedProvider, motor: ResolvedProvider, verify: ResolvedProvider, speech: ResolvedProvider }
pub fn build_models(cfg: config.AppConfig, dir: Option<str>) -> ModelBundle fails { ModelError } needs { std.sys.Env, std.sys.Fs }
pub fn brain_chat(p: ResolvedProvider, messages: Vec<BrainMessage>) -> BrainReply fails { ModelError } needs { http.Client }
pub fn frame_to_png_bytes(f: desktop.Frame) -> Vec<u8> fails { ModelError }   // pkg/image encode
```
Rules: role "disabled" -> `ModelError.NoProvider`; resolve endpoint/model per kind
(`openai-compatible` needs endpoint, default path `/v1/chat/completions` unless endpoint already
ends with a path; `deepseek-chat` -> https://api.deepseek.com; `ollama` -> http://localhost:11434
openai-compatible; `gemini`/`gemini-live` -> Unsupported for phase 1 unless endpoint set).
API key via `config.resolve_provider_key` (env var, then env file, then credentials).
Request JSON: `{"model": ..., "messages": [{"role":..., "content":[{"type":"text","text":...}|{"type":"image_url","image_url":{"url":"data:image/png;base64,..."}}]}], "max_tokens": optional}`
via `@derive(std.Json)`; Bearer auth header when api_key present; response `{"choices":[{"message":{"content":...}}],"usage":{...}}` (tolerate missing usage -> 0).
Base64: `std.enc.base64_str` (check sig with `blood map --sig 'std.enc.*'`). Timeout: use provider
`timeout_secs` via http request config if the http package supports it, else document.
Test with `http.Client.Stub(.empty())` + `http.ClientStubCtrl` (see `/tmp/opencode/blood/pkg/http/README.md`).
Check pkg/image API before using (`/tmp/opencode/blood/pkg/image/README.md`).

### B. `control.blood` — namespace `blooddrive.control` (agent 2)
Mirror Rust `src/control/` phase-1 core (owner.rs/work.rs subset). Export exactly:
```blood
@derive(Copy, std.Eq, std.Show)
pub enum TaskKind { Run, Plan, Guide }
pub fn task_kind_from_str(s: str) -> Option<TaskKind>       // run|plan|guide
pub fn task_kind_to_str(k: TaskKind) -> str
@derive(Copy, std.Eq, std.Show)
pub enum FinishDisposition { Completed, Blocked }
pub struct TaskFinish { status: FinishDisposition, summary: str }
@derive(std.Eq, std.Show)
pub enum ModelAction {                                  // parsed from the model's JSON reply
    Move { point: desktop.NormPoint }, Click { point: desktop.NormPoint, button: desktop.MouseButton, count: u8 },
    Press { button: desktop.MouseButton }, Release { button: desktop.MouseButton },
    Drag { from: desktop.NormPoint, to: desktop.NormPoint, button: desktop.MouseButton },
    Scroll { target: desktop.NormPoint, delta: i32 }, Key { chord: Vec<str> }, Text { text: str }, Wait { secs: f64 },
}
pub struct ParsedReply { actions: Vec<ModelAction>, finish: TaskFinish }
pub fn parse_model_reply(text: str) -> ParsedReply fails { ControlError }
@derive(std.Eq, std.Show)
pub enum ControlError { Model { detail: str }, Backend { detail: str }, InvalidAction { detail: str }, Interrupted }
pub struct TurnRecord { turn: u64, observation_id: u64, actions: Vec<desktop.Primitive>, reply: str, applied: bool, note: str }
pub struct SessionResult { status: FinishDisposition, summary: str, turns: u64, observations: u64, applied: Vec<desktop.Primitive>, stopped_by_user: bool }
pub struct SessionOptions { prompt: Option<str>, text_only: bool, transcript: bool, headless: bool, task_kind: Option<TaskKind>, config_path: Option<str> }
pub fn apply_primitive(p: desktop.Primitive, bounds: desktop.Rect) needs { desktop.Backend } fails { desktop.DesktopError }
pub fn run_session(opts: SessionOptions, cfg: config.AppConfig, bundle: models.ModelBundle, memory: Vec<str>) -> SessionResult fails { ControlError, models.ModelError, desktop.DesktopError } needs { desktop.Backend, http.Client, std.sys.Env, std.sys.Fs }
```
Model reply JSON contract (put in the system prompt): `{"actions":[{"type":"move","x":0.5,"y":0.5},{"type":"click","x":0.2,"y":0.3,"button":"left","count":1},{"type":"press","button":"left"},{"type":"release","button":"left"},{"type":"drag","from":{"x":0.1,"y":0.1},"to":{"x":0.4,"y":0.4},"button":"left"},{"type":"scroll","x":0.5,"y":0.5,"delta":3},{"type":"key","keys":["ctrl","s"]},{"type":"text","text":"hello"},{"type":"wait","secs":1.0}],"summary":"...","status":"completed"|"blocked"}` — parse leniently (unknown action types -> InvalidAction detail; missing status -> Completed; `ParsedReply` from `std.json.decode` into `@derive(std.Json)` structs).
`apply_primitive` mapping (resolve NormPoint via `norm_to_pixel` against `bounds`): Move->move_to; Click->move_to + button press/release `count` times; Press/Release->button; Drag->move_to(from), press, move_to(to), release; Scroll->move_to(target) + wheel(delta); Key->chord: press all, release reverse; Text->type_text; Wait stays in ModelAction (run_session sleeps via std.time/std.perf).
`run_session` loop (mirror Rust owner/work): build system prompt (task kind rules + memory entries + capture description), per turn: bounds = `capture_bounds(CaptureRequest{monitor_id: cfg.control.monitor_id, max_size: .None, full_desktop: cfg.control.default_capture_source == "full_desktop"}, Backend.monitors()?)`, observation id increments from 1, `Backend.capture(bounds)?` -> PNG bytes (`frame_to_png_bytes`) unless `text_only`, BrainMessage user = prompt text + ImagePng, `models.brain_chat(bundle.brain, messages)?`, parse reply, history keeps last N replies (cap ~8 turns), Plan/Guide: record actions but `applied: false` (no side effects), Run: `apply_primitive` each; enforce `cfg.control.max_task_responses` (turns) and `max_task_secs` (elapsed via `std.perf.now_ns()`); user-interrupt: after each turn compare `Backend.pointer()?` to previous — moved -> `stopped_by_user: true`, break; interactive prompt loop when `opts.prompt` is None: read a line from stdin (`std.sys.Stdio`... use `read_all_bytes` or line API — check `blood map --sig 'std.sys.Stdio.*'`), empty line + "quit"/"exit" finishes; `TaskFinish` status Completed/Blocked ends the loop. `--dev`/`--transcript` -> `dbg()`/stderr notes. Tests: `provide { desktop.Fake, http.Client.Stub(.empty()) }` with canned chat JSON; assert parsed actions, Plan/Guide skip application, limits stop the loop, interrupt detection with a moved Fake pointer (Fake is stateless — test interrupt via a small local layer in your test file if needed).

### C. `logging.blood`, `telemetry.blood`, `session.blood` (agent 3)
Mirror Rust `src/logging/`, `src/telemetry/`, `src/session.rs`.
- `logging.blood` namespace `blooddrive.logging`: `LogLevel{Trace,Debug,Info,Warn,Error}` (Copy,Eq,Show, Ord), `LogOverrides{level: Option<LogLevel>, domains: Vec<(str, LogLevel)>}` + `parse_log_spec(spec: str) -> LogOverrides` ("warn,control=debug" form; invalid -> keep default), `LoggingSettings{level: str, format: str, max_file_bytes: u64, file: Option<str>}` + defaults (level "warn", format "text", 2 MiB), `pub fn emit(logger: Logger, level: LogLevel, domain: str, msg: str)` writing text (`2026-12-29T12:00:00Z WARN control: msg`) or jsonl (`{"ts":...,"level":...,"domain":...,"msg":...}`) lines to stderr and/or a file with rotation when `max_file_bytes` exceeded (rename `.1`, truncate). `Logger` struct holds settings+overrides+file state; `pub fn logger_from(settings, overrides, role: str) -> Logger`. File paths: bare filename follows the runtime dir (see telemetry contract). Levels filter: emit only if level >= effective (domain override wins over global). Timestamps via `std.time` (check sigs `blood map --sig 'std.time.*'`); fall back to `std.perf.now_ns()`-derived UTC if needed.
- `telemetry.blood` namespace `blooddrive.telemetry`: `pub fn runtime_dir() -> Option<str>` (`$XDG_DATA_HOME` or `$HOME/.local/share` + "/blooddrive" — this is THE shared runtime dir contract; logging/cli use it), `UsageEvent{ts: str, role: str, provider: str, model: str, prompt_tokens: u64, completion_tokens: u64, cost_usd: f64}` + `@derive(std.Json)`, `JsonlLedger` (path = runtime_dir()/usage.jsonl): `pub fn ledger() -> Option<JsonlLedger>`, `record_usage(ledger, event) fails { TelemetryError }` (append one JSON line, create dir), `UsageSummary{days: u64, events: u64, total_prompt_tokens: u64, total_completion_tokens: u64, total_cost_usd: f64, by_model: Vec<(str, u64, u64, f64)>}` + `usage_summary(ledger, days) fails { TelemetryError }` (filter ts within N days — parse RFC3339 with std.time), `HistoryRecord{ts: str, task: str, status: str, turns: u64}` + `history_records(ledger, days)` reading `runtime_dir()/history.jsonl` (same JSONL pattern; `record_history` too). `TelemetryError{Io{detail},Bad{detail}}`.
- `session.blood` namespace `blooddrive.session`: mirror Rust `src/session.rs`: `Session{X11,Wayland,Headless}` (Copy,Eq,Show), `session_from_str(s) -> Option<Session>` ("x11"|"x"|"xorg", "wayland"|"wl"), `ProbeOutcome{Ready{session: Session},Unreachable{detail: str},Headless}`, `detect_session() -> ProbeOutcome needs { std.sys.Env, std.sys.Fs }`: XDG_SESSION_TYPE parse; WAYLAND_DISPLAY set -> probe `$XDG_RUNTIME_DIR/<name>` (or absolute) socket exists; DISPLAY set -> probe `/tmp/.X11-unix/X<n>` and `/tmp/.X<n>-lock` liveness (n from ":<n>.<m>"); both -> Wayland unless XDG_SESSION_TYPE=x11 -> `Ready{X11}` is fine (phase 1: pick Wayland, note ambiguity); neither -> Headless. `resolve_session(choice: Option<Session>, forget: bool) -> Session needs { std.sys.Env, std.sys.Fs }`: `--session` wins; else persisted choice at `runtime_dir()/session` file (read/write; `--forget-session` deletes it); else `detect_session()` (Unreachable -> fail soft to Headless with a note function `describe_session`). `x11_display_name() -> Option<str>`: normalize `$DISPLAY` (":97" -> ":97.0" style, mirror Rust `RuntimeScope::from_display` loosely; document choice). Tests: Fake Fs/MemFs? session detection needs env+fs — use `provide { std.sys.MemFs }` + a TestEnv layer if std has one (`blood map --sig 'std.sys.Env*'` — there is `std.sys.Env.Snapshot`; check how to provide env values in tests, e.g. std test layers) else test pure parts (`session_from_str`, display parsing).

### D. `mcp_server.blood`, `connect.blood` (agent 4)
Mirror Rust `src/mcp.rs` + `src/connect/`.
- `mcp_server.blood` namespace `blooddrive.mcp_server`: use `pkg/mcp` (+ `pkg/mcp/stdio` for the newline-delimited JSON-RPC transport) — read `/tmp/opencode/blood/pkg/mcp/README.md` FIRST. Tools (each with inputSchema): `screen_capture` (args: full_desktop bool -> PNG bytes as base64 text content or image content per pkg/mcp support), `click` (x,y normalized 0..1, button "left"|"right"|"middle", count 1..3), `move_cursor` (x,y), `type_text` (text), `press_key` (keys: array of chord names), `scroll` (x,y,delta), `get_active_window` (-> title/app/bounds JSON), `open_url` (url -> spawn via `std.sys.Process.run` with xdg-open, report disposition). Export:
```blood
pub struct McpError { ... }  // your choice
pub fn print_server_config(binary: str) -> str    // {"mcpServers":{"blooddrive":{"command":"<binary>","args":["mcp"]}}} pretty JSON
pub fn run_mcp_server(headless: bool, cfg_path: Option<str>) fails { McpError } needs { std.sys.Stdio, desktop.Backend, std.sys.Fs, std.sys.Env, std.sys.Process }
```
  `run_mcp_server` loads config (`config.load_config`), picks backend (X11 unless headless with no display -> Fake? no: headless keeps X11 tools, HUD hidden — HUD is phase 2; just wire tools to `desktop.Backend`), serves stdio until EOF.
- `connect.blood` namespace `blooddrive.connect`: mirror Rust `src/connect/mod.rs` (read it for real host config paths/keys). Export:
```blood
@derive(Copy, std.Eq, std.Show)
pub enum HostKind { ClaudeCode, Codex, Opencode, Cursor, Antigravity, GithubCopilot }
pub fn host_from_str(s: str) -> Option<HostKind>    // claude-code, codex, opencode, cursor, antigravity, github-copilot (+aliases)
pub fn host_to_str(h: HostKind) -> str
pub enum ConnectError { Io { detail: str }, NoHome, BadConfig { detail: str } }
pub enum ConnectOutcome { Registered { path: str, changed: bool }, Removed { path: str, changed: bool } }
pub fn connect(host: HostKind, binary: str, path_override: Option<str>) -> ConnectOutcome fails { ConnectError } needs { std.sys.Fs, std.sys.Env }
pub fn disconnect(host: HostKind, path_override: Option<str>) -> ConnectOutcome fails { ConnectError } needs { std.sys.Fs, std.sys.Env }
```
  Merge the mcpServers entry into each host's config WITHOUT clobbering existing keys (JSON hosts: read-modify-write with std.json; toml host (codex): minimal line edit or full regenerate — document). Config paths from the Rust source (e.g. claude-code `~/.claude.json`, codex `~/.codex/config.toml`, opencode `~/.config/opencode/opencode.json`, cursor `~/.cursor/mcp.json`, github-copilot ...). Verify against Rust `src/connect/`. Tests: MemFs + env stub for HOME; assert registered JSON parses and existing keys survive.

### E. `audio.blood` — namespace `blooddrive.audio` (agent 5)
Mirror Rust `src/audio/` capture/playback/wake core over `pkg/audio` (read `/tmp/opencode/blood/pkg/audio/README.md` FIRST). Export:
```blood
pub enum AudioError { Unavailable { detail: str }, Device { detail: str }, Format { detail: str }, Busy { detail: str } }
pub struct AudioFormat { sample_rate: u64, channels: u16, bits_per_sample: u16 }   // + defaults 16000/1/16
pub struct DeviceInfo { id: str, name: str }
pub struct AudioFrame { samples: Vec<f64>, sample_rate: u64 }   // mono f64 [-1,1]
pub struct WakeSettings { enabled: bool, words: Vec<str>, early_asr_ms: u64, min_silence_ms: u64, min_speech_ms: u64 }  // defaults from Rust ControlSettings: false, [], 250, 600, 100
pub service Audio {
    fn list_input_devices() -> Vec<DeviceInfo> fails { AudioError };
    fn list_output_devices() -> Vec<DeviceInfo> fails { AudioError };
    fn capture_ms(fmt: AudioFormat, ms: u64) -> AudioFrame fails { AudioError };
    fn play(fmt: AudioFormat, frame: AudioFrame) fails { AudioError };
    fn default_input() -> Option<str> fails { AudioError };
}
pub layer Live: Audio needs { ... }   // over pkg/audio
pub layer Silent: Audio               // deterministic no-op for tests/headless (capture returns zeros)
pub fn wake_words_from(cfg_settings...) -> WakeSettings   // from control settings if present
pub fn detect_wake(transcript: str, settings: WakeSettings) -> Option<str>   // case-insensitive substring of any wake word; None when disabled
```
Port the Rust energy/wake heuristics you can purely (`min_silence_ms`/`min_speech_ms` gating on captured frames: RMS energy threshold helper `pub fn frame_rms(f: AudioFrame) -> f64`). Full ASR/TTS providers are phase 2 (models owns speech routes) — keep audio I/O focused. Tests: Silent layer + `detect_wake` + `frame_rms` + defaults.

## Verification (every agent, before finishing)

```sh
export PATH="$HOME/.blood/bin:$PATH"
cd /home/gumbyj/Desktop/blooddrive
blood check --all-errors        # fix ALL diagnostics that point at YOUR files
blood test                      # your tests must pass; ignore other files' breakage
blood lint                      # fix warnings in your files if quick
```
- Concurrent agents share the store; if check/test report store/lock conflicts, retry with
  `blood check --db /tmp/opencode/dd-<yourname>.db` (same for test).
- Do NOT run `blood build` (the lead does integration builds).
- Diagnostics in files you don't own: ignore (another agent is mid-write).
- Keep code commented like the existing files (`///` doc comments on every pub item).

## Lead (integration) owns

`cli.blood`, `doctor.blood`, `main.blood`, `package.blood`, `FEATURE_CHECKLIST.md` status updates,
cross-module wiring, the final build + full test/lint pass. Report your module's public API in your
final message so integration can wire it.
