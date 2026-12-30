# BloodDrive wave 3 — full-parity workstreams

Goal: complete DeskDive feature parity + local-first voice + native Linux (GNOME Wayland)
support, targeting the user's machine (RTX 5090, Ryzen 7 9800X3D, 128GB DDR5, Basalt
local inference at http://127.0.0.1:8081/v1, model "Qwen4-35B-A3B Heretic", OpenCode
integration, Ubuntu GNOME Wayland).

Same rules as `ARCHITECTURE.md`: read its Blood cheat sheet first; Rust reference at
`/tmp/opencode/deskdive` (upstream pin 68349a8); Blood std/pkg docs via `blood guide`
and `blood map --sig` (repo clone at `/tmp/opencode/blood` when ready). One package;
agents own ONLY the files their contract lists; report shared-file needs to the lead.
Sibling namespaces need full qualification (`blooddrive.desktop.X` from another
`blooddrive.*` file). Verify with `blood check --all-errors` + `blood test` before
finishing (use `--db /tmp/opencode/dd-<yourname>.db` on store conflicts). Lead owns
`package.blood`, `main.blood`, `cli.blood`, `doctor.blood`, `config.blood`,
`credentials.blood`, `desktop*.blood`, `policy.blood`, `PARITY.md`, `FEATURE_CHECKLIST.md`
and integration builds.

Completion levels tracked in `PARITY.md` (lead maintains): Missing / Implemented /
Compiles / Unit tested / Integration tested / Hardware verified. A feature is only
"done" past the level it actually reaches; never claim hardware verification from a
simulated test.

## Lead — phase-1 critical defects (no agent)

Regression-test first, then fix, in lead-owned files (`control.blood`, `main.blood`,
`cli.blood`, `mcp_server.blood`, `doctor.blood`, `policy.blood` (new), `config.blood`):

1. `plan`/`guide` CLI fall through to Run mode (`.None` kind override) → pass real kinds.
2. Plan never executes desktop actions (enforce + test).
3. Guide only observes and annotates (records suggestions, prints them, no side effects).
4. Functional stop/pause/resume/reset: the control file (`run/control`) is polled by the
   session loop (new `blooddrive.policy.SessionControl` + cancellable waits).
5. Stop interrupts active model requests (fork + `CancelToken`), execution, waits
   (cancellable sleep), recording and audio playback.
6. Release all automation-held keys/buttons on interruption, failure and exit
   (`defer` → `Backend.release_all_inputs()`).
7. Blocked model responses (`status: "blocked"`) never execute attached actions.
8. Blocked apps / private apps / blocked regions enforced before capture and execution
   (new `blooddrive.policy`: app check vs foreground window, frame masking for blocked
   regions, point rejection, detailed refusal reasons).
9. MCP tools route through the same policy enforcement (no bypass).
10. Config edits/migration preserve existing settings (provider edit keeps untouched
    fields; migrate writes a `.bak` backup; unknown-but-decoded keys survive).
11. Interactive stdin repeating commands (`read_prompt_lines` never pops leftover).
12. Task-limit and timeout reporting accurate (stop_reason, elapsed, limits in output).
13. (Agent M) real `vision_max_edge` resizing.
14. (Agent M) localhost API authentication + endpoint normalization.
15. Headless behavior explicit: fake backend labeled "simulated" in self-check/doctor/run.
16. Zero compiler/lint diagnostics at integration time (lead resolves cross-file ones).

## K. `engine.blood` — namespace `blooddrive.engine` (phase 2: shared control engine)

Files: `engine.blood`, `engine_tests.blood`. Build the authoritative desktop control
engine that ALL action paths (CLI, MCP, voice, daemon, agents, UI) route through.
Consumes `blooddrive.desktop.Backend` and the lead's `blooddrive.policy` API:

```blood
// Ownership + permissions
pub struct OwnerGrant { client: str, session: u64, allowed: Vec<engine.ActionClass>, expires_ns: u64 }
pub enum ActionClass { Mouse, Keyboard, Text, Capture, Audio, Overlay, Record }
pub enum Refusal { NotOwner, Expired, BlockedApp { app: str }, BlockedRegion { reason: str },
                    NoPermission { class: ActionClass }, StaleObservation { id: u64 }, Busy }
pub struct Claim { token: u64, holder: str }   // exclusive execution ownership
pub service Engine {
    fn claim(holder: str) -> Result<Claim, Refusal> fails { blooddrive.desktop.DesktopError };
    fn release(claim: Claim) fails { blooddrive.desktop.DesktopError };
    fn permit(class: ActionClass) -> Result<(), Refusal>;
    fn execute(prims: Vec<blooddrive.desktop.Primitive>, bounds: blooddrive.desktop.Rect, claim: Claim)
        -> Result<Vec<blooddrive.desktop.Primitive>, Refusal> fails { blooddrive.desktop.DesktopError };
}
```

Mirror upstream `src/control/` modules: `owner.rs` (exclusive execution ownership),
`authority.rs` (session-scoped permissions), `policy.rs`/`block.rs` (consume
`blooddrive.policy`), `gate.rs` (local confirmation dialogs — seam: `ConfirmGate`
service with a `AutoConfirm` layer for tests/headless and a `Console` layer that asks
on stderr), `claim.rs` (claims/leases with expiry), `hold.rs` (held inputs registry:
keys/buttons automation holds, released on interruption/failure/exit), `motion.rs`
(smooth eased pointer movements: `ease_motion(from, to, steps) -> Vec<NormPoint>`,
configurable speed; accurate click/drag/scroll), `validation.rs` (observation IDs +
expiration, stale-target rejection, window focus validation before acting),
`lineage.rs` (action lineage: which observation/turn produced which primitive),
`execution.rs` (bounded multi-action workflows: max actions per turn, post-action
observation, recovery from failed/interrupted actions).

Also: double-Escape emergency stop detection helper, coordinate translation helpers
(normalized ↔ pixel per monitor, fractional scale aware), unicode/clipboard-safe text
entry helper (delegate to `Backend.type_text`; document clipboard strategy).

Config knobs (read from `blooddrive.config.ControlSettings`; report new fields the
lead must add to `config.blood`): execution speed, max actions per turn, confirmation
on/off, observation TTL.

Tests: Fake backend + AutoConfirm; exclusive ownership (second claim refuses), expired
claim refuses, blocked app refuses with reason, held inputs released on interruption,
eased motion endpoints exact, stale observation rejected, bounded workflow stops at
limit, double-Escape mapping.

## L. `voice.blood` — namespace `blooddrive.voice` (phase 3: full local voice)

Files: `voice.blood`, `voice_tests.blood`. Complete two-way offline voice, mirroring
upstream `src/audio/` + `src/models/speech/` + `src/models/voice_output.rs`.

Voice input: PipeWire + ALSA microphone support (via `pkg/audio` + `std.sys.Process`
shells to `arecord`/`pw-dump` for enumeration like the existing `audio.blood` Live
layer), enumeration/selection, continuous streaming, push-to-talk, hands-free,
configurable wake words, VAD, silence detection, noise filtering, echo suppression
(seam), partial/final transcripts, speech interruption/cancellation, spoken emergency
stop ("stop", "quiet", "cancel"), microphone disconnect/recovery, configurable timing
(`early_asr_ms=250`, `min_silence_ms=600`, `min_speech_ms=100` defaults), optional
local end-of-turn detection.

Local STT: faster-whisper + whisper.cpp support behind a `SpeechToText` service with
an OpenAI-compatible `/v1/audio/transcriptions` fallback (multipart POST via
`std.sys.Process` curl or http package); default engine faster-whisper `small.en`
CPU INT8; larger models + optional GPU; models stay resident (no reload between
commands); configurable language/model; must not steal VRAM Basalt needs (document
CPU-int8 default, GPU opt-in).

Local TTS: `TextToSpeech` service — Piper neural, Kokoro (practical), FFmpeg flite
fallback, OpenAI-compatible `/v1/audio/speech`; streaming PCM playback via the
existing `blooddrive.audio.Audio` service; configurable voice/speed/volume;
interruptible (stop speaking immediately); assistant must not hear itself (playback
gates the mic capture window — document the half-duplex strategy).

Local voice service seam: `http://127.0.0.1:8178/v1/audio/transcriptions` and
`/v1/audio/speech` (the user's suggested endpoints) — define the request/response
JSON contracts in doc comments so an external service (e.g. a small Python/whisper
server) can be dropped in; ship a `LocalService` layer that POSTs to them and a
`Bundled` layer that shells to `whisper-cli`/`piper` binaries when present.

Speak only finalized visible responses; never read internal reasoning or tool
payloads aloud (enforce at the seam: `speak_final(text)` filters).

Tests: STub HTTP for transcription/speech endpoints, wake-word gating, VAD heuristics
on synthetic frames, interruption stops playback, emergency phrases, self-hearing
guard. Use `audio.Silent` + http stubs; no live mic required in unit tests.

## M. `models.blood` — namespace `blooddrive.models` (phase 5 + defects 13/14)

Files: `models.blood`, `models_tests.blood` ONLY. Keep the existing public API
(`ModelError`, `BrainContent`, `BrainMessage`, `BrainReply`, `ResolvedProvider`,
`ModelBundle`, `build_models`, `brain_chat`, `frame_to_png_bytes`) source-compatible
where possible; extend, don't break. Requirements:

- Defect 13: real `vision_max_edge` resizing — resize captured frames so max edge ≤
  setting before PNG encode (pkg/image; nearest/bilinear; keep aspect). Wire through
  `frame_to_png_bytes` (add an overload or param with a default) and the session path.
- Defect 14: endpoint normalization — endpoint ending in `/v1` (e.g. Basalt
  `http://127.0.0.1:8081/v1`) must NOT get `/v1/chat/completions` appended twice;
  endpoints with no path get `/v1/chat/completions`; endpoints with a full path are
  used as-is. Localhost auth: keyless loopback providers (127.0.0.1/localhost) work
  without any API key (no Bearer header when key absent; empty/whitespace keys
  treated as missing).
- First-class provider kinds: `basalt` (default endpoint http://127.0.0.1:8081/v1,
  keyless), `llama.cpp`/`llamacpp` (http://127.0.0.1:8080/v1 default), `ollama`
  (existing), `lmstudio` (http://127.0.0.1:1234/v1), `openai-compatible` (existing),
  `deepseek` (existing), `gemini` (existing Unsupported seam). Separate local vision
  model support (`vision` role config or per-provider vision model field).
- Streaming responses: `brain_chat_stream(p, messages, on_delta)` seam — at minimum
  SSE parsing of OpenAI-style `text/event-stream` via the http package (check
  `blood map --sig 'http.*'` for streaming support; if absent, document and provide
  a `stream: bool` request field + chunked read fallback).
- Model discovery: `list_models(p) -> Vec<str>` via `GET {endpoint}/models`
  (respecting normalization); used by doctor/provider test.
- Request cancellation + timeouts: per-provider `timeout_secs` enforced via
  `std.tasks.with_timeout` or http request config; cancellation seam documented.
- Retry + failover: transient HTTP 5xx/timeout retried (max 2, backoff); provider
  failover when a role's provider fails (next configured provider for the role or
  documented single-shot).
- Capability negotiation + context budgets: `ModelCaps { vision: bool, tools: bool,
  streaming: bool, context_tokens: u64 }` probed from `/v1/models` meta when the
  server exposes it (Basalt does: input_modalities, n_ctx) else conservative
  defaults; per-model context budget caps history length.
- Prompt caching where supported: send `prompt_cache_key`/stable system prefix when
  the provider kind supports it (Basalt/OpenAI-compatible); document.
- All five roles (brain/speech/decide/motor/verify) resolvable; one model can serve
  multiple roles (routing already supports; test it).
- Basalt verification: the live server at http://127.0.0.1:8081/v1 exposes
  "Qwen4-35B-A3B Heretic" (text+image+video in, text out, reasoning efforts,
  n_ctx 1048576). `provider test`/doctor should surface modality info when present.

Tests: http.Client.Stub for normalization (each kind × endpoint shape), keyless
loopback (no Authorization header), resize math (pure helper `resize_max_edge`),
retry/failover, discovery parse, streaming parse (if implemented), role sharing.

## N. `desktop_wayland.blood` + `blooddrive_wayland.c` — namespace `blooddrive.desktop` (phase 4)

Files: `desktop_wayland.blood`, `blooddrive_wayland.c`, `desktop_wayland_tests.blood`.
A Wayland layer for the existing `Backend` service mirroring upstream
`src/desktop/wayland/` + `xdg.rs` + `kwin.rs`, prioritizing GNOME Wayland (user's
machine) while staying compatible with KDE Plasma/KWin, Sway, Hyprland:

- Monitors: xdg-output enumeration (name, bounds, scale) — multi-monitor + fractional
  scaling + 4K/high-DPI aware (physical pixel bounds; scale factor reported).
- Capture: prefer XDG Desktop Portal ScreenCast (permission-aware, works on GNOME/
  KDE/Sway/Hyprland) via `std.sys.Process` (gwrom/xdg-desktop-portal D-Bus or the
  `pipr`/`wf-recorder`-style pipe) OR a PipeWire screen stream; document the chosen
  path. Fallback: X11 backend when the session is XWayland/X11.
- Input: native mechanisms per compositor — report honestly (upstream DeskDive itself
  notes Wayland input limits): zwp_pointer_gesture / xdg-decoration-level injection is
  not possible without a compositor portal; use `libinput`-style virtual keyboard via
  UInput (`/dev/uinput`) when permitted, else document the X11/XWayland fallback for
  input. Capability flags must tell the truth per session.
- Active-window tracking + window enumeration: EWMH over XWayland when available;
  Wayland-native via the portal/ext workspace manager when present; otherwise report
  `foreground_window: None` honestly (never fabricate).
- Application launching + window switching: `xdg-open`/`gtk-launch` seam;
  focus stealing via compositor portals when granted.
- AT-SPI semantic tree: seam in `desktop_semantic` style — enumerate via
  `python3 -c` pyatspi or the `at-spi2` D-Bus when present; report unavailable
  otherwise. (May be a stub layer with honest `Unavailable` — phase-4 scope.)
- Screen region capture + cursor tracking + clean captures excluding BloodDrive's own
  UI (document the exclusion strategy: overlay windows marked skip-capture or
  composited out).
- XWayland detection + limitations reported (existing knowledge: rootless windows
  break XGetImage; SHM/pixmap work).
- Register `pub layer Wayland: Backend`; the lead wires selection in `main.blood`
  (session.Session.Wayland → Wayland layer with X11 fallback).

Tests: pure helpers (scale/coordinate translation, capability reporting per session),
layer selection logic; a live compositor test is not required (lead does hardware
verification).

## O. `overlay.blood`, `tui.blood`, `i18n.blood` (phase 8 + wave-2 F/G/J)

Files: `overlay.blood`, `overlay_tests.blood`, `tui.blood`, `tui_tests.blood`,
`i18n.blood`, `i18n_tests.blood`.

- `overlay.blood` (namespace `blooddrive.overlay`): per WAVE2.md contract F, extended
  for phase 8: compact floating pill, expandable conversation panel, live mic
  indicator, states (Listening/Thinking/Speaking/Executing/Idle), live transcripts,
  current task display, pause/resume/stop buttons, local confirmation dialogs,
  draggable/configurable placement, multiple monitors, configurable scaling, themes/
  skins/transparency, pointer trails, guide-mode annotations (arrows, circles, boxes,
  labels, highlights), click-through annotations, automatic screenshot exclusion,
  system tray seam, keyboard shortcuts. Native windowing (pkg/ui) lands behind the
  `Hud` service seam — pure domain (layout/anchors/styles/skins/annotations/plan
  preview/state machine) must be complete and tested; the pkg/ui layer is optional
  this wave but the seam + a `NullHud` layer are required.
- `tui.blood` (namespace `blooddrive.tui`): per WAVE2.md contract G, extended: first-run
  setup wizard, live dashboard, model management, voice configuration, provider
  testing, activity/history, usage statistics, system settings, memory management,
  diagnostics, keybindings; responsive terminal layout. Pure render core (lines out)
  + `pkg/tui` seam. Mirror upstream `src/tui/` + `ui_copy.rs` labels.
- `i18n.blood` (namespace `blooddrive.i18n`): per WAVE2.md contract J with the CORRECT
  9 locales: en, zh-CN, ja, ko, es, pt-BR, ru, de, tr (upstream `Locale::ALL` has 9).
  `Locale.from_tag/detect_system` over LANG/LC_ALL, `MsgKey` catalog covering the
  CLI/doctor/HUD/TUI strings the port emits, `I18nCatalog` with per-locale catalogs
  (compact but real translations for every key; fallback En). Mirror upstream
  `src/i18n/` key list for the strings you cover.

Tests: layout math per anchor/style, annotation layer ops, plan preview mapping, HUD
state machine transitions, TUI tab cycling + key mapping + render dimensions + wizard
flow, locale tag parsing + fallback + one translated string per locale per key sample.

## Integration (lead)

- Wire agent APIs into `main.blood`/`cli.blood`/`doctor.blood` as they land; resolve
  cross-file diagnostics; `package.blood` deps (lead adds).
- `blood check --all-errors`, `blood test`, `blood lint`, native build after each
  integration; commit meaningful milestones.
- Hardware verification on the user's machine (XWayland :0 today; Wayland when a
  session is available): self-check, doctor, bench, live run against Basalt
  (http://127.0.0.1:8081/v1), voice round-trip when the 8178 service exists.
- Maintain `PARITY.md` (completion levels per feature) + `FEATURE_CHECKLIST.md`.
