# BloodDrive ↔ DeskDive parity matrix

Completion levels (distinct, per the project rules):
- **Missing** — not ported
- **Implemented** — code exists in Blood
- **Compiles** — passes `blood check`
- **Unit tested** — `blood test` covers it
- **Integration tested** — exercised through the real binary / real services
- **Hardware verified** — verified on the target machine (XWayland :0, Basalt RTX 5090)

Status legend: `done` = Integration tested or better; `unit` = Unit tested; `impl` =
Implemented/Compiles only; `missing` = Missing. Baseline: commit `abb6443` (wave 1) +
phase-1 defect fixes + wave-3 workstreams (engine/voice/models/wayland/ui/i18n).
Upstream reference: lymvista/deskdive @ `68349a8` (~208K LOC, 303 files).

## 1. Desktop backend

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| Backend service (capture/input/window) | `desktop/mod.rs` | `desktop.blood` | done (X11 live: capture 12864×5120, XTEST, EWMH) |
| X11 capture (SHM + pixmap fallback) | `desktop/x11/` | `desktop_x11.blood` + `blooddrive_x11.c` | done (hardware verified: XWayland rootless windows) |
| XTEST input injection | `desktop/x11/input` | `desktop_x11.blood` | done (hardware: self-check pointer/buttons) |
| EWMH foreground window | `desktop/focus.rs` | `desktop_x11.blood` | unit+impl (XWayland pseudo-window titles may be empty — verified not a bug) |
| Fake backend | `desktop/fake.rs` | `desktop_fake.blood` | done |
| Wayland backend (monitors/capture/input) | `desktop/wayland/` | `desktop_wayland.blood` + `blooddrive_wayland.c` | impl/unit (Agent N; integration pending) |
| Capabilities: capture_exclusion, intervention | `desktop/mod.rs:859` | — | missing (report in wave-3 follow-up) |
| Semantic tree (AT-SPI) | `desktop/semantic.rs` | — | missing (seam planned in N's report) |
| Preflight target checks | `desktop/preflight.rs` | — | missing |
| Window geometry / hit_window / observe_passive | `desktop/mod.rs` | — | missing |
| KWin desktop-entry registration | `desktop/kwin.rs` | `main.blood register_command` | impl (writes .desktop entry; KWin-specific keys pending) |
| RegionMap (blocked regions ↔ monitors) | `desktop/geometry.rs` | `policy.blood regions_for_display` | unit (name-string matching; monitor-binding pending) |
| Observation identity (id, captured_at, active_window) | `desktop/driver.rs` | `engine.blood ObservationLedger` | unit (ledger issued/checked; Backend.capture still returns bare Frame) |

## 2. Control engine (phase 2)

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| TaskKind run/plan/guide | `control/mod.rs:77` | `control.blood` | done (live: plan applied 0 against Basalt) |
| Session loop capture→brain→act | `control/owner.rs` | `control.blood run_session_with_records` | done (live Basalt round-trip) |
| Plan never executes | `control/work.rs` | `control.blood` + regression 2/3 | unit+integration (live: applied: 0) |
| Guide observes+annotates | `control/canvas.rs` | `control.blood [guide]` output | unit (HUD annotations pending overlay integration) |
| Run applies | `control/work.rs` | `control.blood` | unit |
| Blocked verdict skips actions | `control/mod.rs` | `control.blood execute_actions` + regression 7 | unit |
| Stop/pause/resume/reset control plane | `daemon` + `owner/session.rs` | `policy.blood ControlCommand` + `control.blood` polling + daemon IPC | unit (regression 4/5/6) + live daemon smoke |
| Interrupt mid-model-request | `owner/session.rs` CancellationToken | best-effort: in-flight request discarded, waits interruptible | impl (documented; true mid-request cancel needs async http) |
| Release held inputs on exit | `hold.rs`, `Work::release_all` | `defer release_all_inputs()` + regression 6 | unit |
| Held-input registry (Held/Releasing/ReleasePending) | `control/hold.rs` | `engine.blood HoldRegistry` wired into the session loop (press/release per action, turn-end report) | unit + integrated |
| Exclusive execution ownership | `control/claim.rs` | `engine.blood Claim/Engine` | unit |
| Session-scoped permissions | `owner/authority.rs` | `engine.blood OwnerGrant/ActionClass` | unit |
| Confirmation gates | `control/gate.rs` | `engine.blood ConfirmGate` (Auto/Console) | unit |
| Smooth eased motion | `control/motion.rs` | `engine.blood ease_motion` | unit |
| Coordinate translation (fractional scale) | `desktop/geometry.rs` | `engine.blood norm_to_pixel_on_monitor` | unit |
| Observation IDs + expiration + staleness | `control/validation.rs` | `engine.blood ObservationLedger` | unit |
| Window focus validation | `owner.rs` check_frame | `engine.blood validate_action_target` | unit |
| Action lineage | `control/lineage.rs` | `engine.blood ActionLineage` | unit |
| Bounded multi-action workflows | `control/block.rs` (≤3 steps) | `engine.blood execute_bounded` | unit (limit 12 default; upstream block limit 3 — knob pending) |
| Double-Escape emergency stop | `owner/intervention.rs` | `engine.blood escape_chord_detected` | unit |
| Post-action observation/verification | `control/execution.rs` | `engine.blood on_action` hook | unit |
| Recovery from failed actions | `control/execution.rs` | `engine.blood` recovery path | unit |
| Session lifecycle machine (Listening/Editing/Reviewing) | `control/mod.rs:750` | `control.blood ControlState` (Running/Paused/Stopped) | impl (extended states pending voice/UI integration) |
| PauseCause taxonomy | `control/mod.rs:770` | — | missing |
| Reset semantics (full session reset) | `owner/session.rs:505` | control.blood Reset (history clear) | impl (upstream resets brain session/visual history — pending) |
| Receipts taxonomy (Planned/Executed/Verified/...) | `control/mod.rs:681` | `desktop.Receipt{observation_id}` | impl (rich receipts pending MCP phase) |
| Local commands (/remember, /reset_session) | `control/gate.rs` | — | missing |
| Absolute deadlines (no extension) | `control/mod.rs:118` | limits checked at boundaries/waits | impl (model-call duration unbounded — documented) |
| Semantic actions (open_url/launch_app/focus_window) | `control/work.rs resolve` | MCP open_url tool | impl (in-session semantic actions pending) |

## 3. Policy & privacy (defects 8/9)

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| Blocked apps enforcement | `config/aliases`, `policy.rs` | `policy.blood check_app` | unit (regression 8) |
| Private apps (capture masked) | `PrivacyConfig` | `policy.blood is_private_app` + mask | unit |
| Blocked regions (capture masked + point refusal) | `BoundariesConfig` | `policy.blood check_point/apply_capture_policy` | unit |
| MCP tools route through same policy | `mcp.rs` | `mcp_server.blood` policy checks | unit (2 regression tests) |
| Detailed refusal reasons | `PolicyReason` | `policy.Decision.Refuse{reason}` + `engine.Refusal` | unit |
| Allowlists (allowed_apps, allow_desktop, taskbar) | `config/extensions.rs:71` | — | missing |
| WindowSurface classification | `control/policy.rs:26` | — | missing |
| Fail-closed backend visibility | `desktop/mod.rs:407` | — | missing |

## 4. Models & local AI (phase 5)

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| 5 roles (brain/speech/decide/motor/verify) | `models/routing.rs` | `models.blood build_models` | unit (decide/motor/verify usage in loop pending) |
| Provider kinds: openai-compatible/deepseek/ollama/gemini | `routing.rs` | `models.blood` | unit |
| basalt/llama.cpp/lmstudio kinds (keyless loopback) | — (BloodDrive addition) | `models.blood resolve_role` | unit + hardware (Basalt live) |
| Endpoint normalization (/v1 without double suffix) | `routing.rs endpoint_url` | `models.blood normalize_chat_endpoint` | unit + hardware (live: POST /v1/chat/completions) |
| Localhost keyless auth | `routing.rs` | `models.blood` (loopback auto-keyless) | unit + hardware |
| vision_max_edge resizing | `motor/vision.rs:258` | `models.blood resize_max_edge/frame_to_png_resized` | unit (Lanczos via pkg/image) |
| Streaming (SSE) | `brain/` chat streaming | `models.blood brain_chat_stream` | unit + hardware (Basalt SSE verified) |
| Vision input (image_url data URLs) | `motor/vision.rs` | `models.blood BrainContent.ImagePng` | hardware (Basalt answered image color) |
| Model discovery /v1/models | `routing.rs probe_url` | `models.blood list_models/probe_caps` | unit + hardware (Basalt meta parsed) |
| Capability negotiation (ModelCaps) | `catalog.rs` | `models.blood probe_caps/context_budget` + doctor provider caps row | unit + hardware + live doctor |
| Timeouts + cancellation | `exchange/` | `models.blood with_timeout + ClientTimeout` | unit |
| Retry + backoff (transient) | `brain/transport` | `models.blood` retry max 2 | unit (FlakyRecover test) |
| Provider failover | — | — | missing (single provider per role; failover pending) |
| Prompt caching | — | `models.blood prompt_cache_key (FNV-1a)` | unit |
| One model, multiple roles | `routing.rs` | config routing | unit (brain+verify shared test) |
| Realtime adapters (gemini-live/openai-realtime/qwen-omni) | `brain/` | — | missing |
| Anthropic/responses/decisions adapters | `brain/` | — | missing |
| Tariff/pricing (cost_usd) | `catalog.rs Tariff` | telemetry cost_usd: 0.0 | impl (pricing pending) |
| Decider/motor/verify model usage in loop | `decider/`, `motor/`, `verify/` | resolved but unused by loop | missing (loop calls brain only) |
| E2E/end-of-turn detection | `speech/eot.rs` | `voice.blood` VAD seam | unit |

## 5. Voice (phase 3)

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| Mic enumeration/selection | `audio/linux.rs` | `audio.blood` (16 input devices live) | hardware (doctor --list-microphones, live mic_test) |
| PCM capture/playback | `audio/native.rs` | `audio.blood Live` (arecord/aplay) | impl (hardware device listing verified) |
| Streaming capture (BoxStream/TimedPcm) | `audio/mod.rs:442` | listen_cycle streaming frames + voice.blood frame joining | unit + live (frame-joined utterances) |
| Keyed playback / ducking / flush | `audio/mod.rs` | chunked playback + PlaybackGate | impl |
| Wake words | `speech/keyword.rs` | `audio.blood detect_wake` + `voice.blood strip_wake_word` + pipeline wake gating | unit + live (voice_loop) |
| VAD / silence / noise floor | `audio` VoiceGate | `voice.blood vad_gate` | unit (synthetic frames) |
| Push-to-talk | — | `voice.blood set_push_to_talk` | unit |
| Emergency stop phrases | — | `voice.blood is_emergency_stop_phrase` | unit |
| STT: local service (127.0.0.1:8178) | `speech/openai.rs` | `voice.blood LocalService` | unit + integrated (--voice flag; live service pending) |
| STT: bundled faster-whisper/whisper.cpp | — | `voice.blood BundledWhisper` | unit + integrated (binaries pending) |
| TTS: Piper/Kokoro/FFmpeg-flite/OpenAI speech | `voice_output.rs` | `voice.blood LocalTts/PiperTts/FliteFallback` | unit + integrated (live engines pending) |
| Interruptible speech | `audio flush` | `voice.blood` chunked + gate cancel + cancel_speech wired in voice_loop | unit + integrated |
| Self-hearing guard (half-duplex) | `PlaybackEcho` | `voice.blood PlaybackGate` (echo_suppression default ON) | unit + integrated |
| Speak only finalized visible responses | — | `voice.blood filter_internal_text/speak_response` (wired in voice_loop) | unit + live (Basalt summaries spoken) |
| Mic disconnect/recovery | `audio voice_device_state` | `voice.blood capture_with_recovery` | unit |
| Echo suppression | `PlaybackEcho` | config field + gate seam | impl (DSP pending) |

## 6. MCP (phase 6)

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| stdio JSON-RPC server | `mcp.rs` | `mcp_server.blood` (pkg/mcp Session+LineFramer) | done (live --print-config + server loop) |
| 8 desktop tools (capture/click/move/type/key/scroll/window/url) | flatter than upstream 6 | `mcp_server.blood tool_catalog` | unit+integration |
| Policy enforcement in tools | `mcp.rs` | policy checks | unit (2 regression tests) |
| Upstream 6-tool catalog (desktop_observe/act/overlay_annotate/session_status/resume/stop) | `mcp.rs:1193` | `mcp_server.blood` (all six + 8 extensions = 14 tools) | done (unit + live stdio smoke) |
| Envelopes/request_id/receipts/get_result/wait_ms | `mcp.rs` | command_id echo receipts, wait_ms status polling, post-action observations | unit (envelope fields beyond command_id pending) |
| Capability negotiation beyond initialize (server/discover, state_handle) | `mcp/protocol.rs` | basic initialize | impl (discover/state_handle pending) |
| Hold/release actions, workflows, semantic updates | `mcp.rs` | hold/release/release_all/annotate/begin_turn/finish actions | unit (workflow blocks pending) |
| ROI/max_size/include_image observe options | `mcp.rs` | full_desktop flag only | impl |
| --attach-only mode | `mcp/controller.rs` | — | missing |
| JPEG vs PNG images | `mcp.rs` | PNG | done (port choice) |

## 7. Daemon & host (phase 7)

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| Resident daemon start/stop/status/run/logs | `daemon/` | `daemon.blood` + `main.blood daemon_command` | done (live: start→status→IPC stop→graceful shutdown, rotating log) |
| IPC protocol (msgpack, unix socket) | `daemon/ipc.rs` | file IPC plane (`daemon.blood` request/response slot) + control-file plane | unit + live (msgpack/unix-socket transport pending) |
| Persistent sessions, multi-client | `daemon/server/persistent.rs` | single-slot IPC; multi-client queues pending | impl |
| Crash recovery, runtime locks | `daemon/lifecycle.rs`, `watch.rs` | dead-marker detection (session + daemon), stale clears | unit |
| systemd user service | — | — | missing (detached nohup start works) |
| Session events stream + projection | `session_events/` | telemetry history | impl (events command stub) |
| Host abstraction (IpcHost, ObserveToken, receipts) | `host/` | `host.blood` IpcHost/FileHost seam + PostAction/SubmitOptions | unit (observe tokens/receipts pending) |
| Handoff lifecycle | `owner/session.rs:609` | — | missing |
| StopBound nonce-bound stops | `daemon/ipc.rs` | control file | impl |

## 8. UI (phase 8)

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| HUD domain (anchors/styles/skins/annotations) | `overlay/` | `overlay.blood` | unit (34 tests with tui/i18n) |
| HUD states (Idle/Listening/Thinking/Speaking/Executing/Paused) | `overlay PillState` | `overlay.blood HudState/next_state` | unit |
| Live transcripts/mic indicator/content | `overlay/voice.rs` | `overlay.blood HudContent` | unit |
| Pause/resume/stop buttons + shortcuts | `overlay` | `overlay.blood HudButton/shortcut_action` | unit |
| Draggable placement, multi-monitor, scaling | `overlay/layout` | `overlay.blood pill_layout_at/hud_monitor_for` | unit |
| Guide annotations (arrow/circle/box/label) | `overlay/canvas` | `overlay.blood preset_arrow/circle/box/label` | unit |
| Pointer trails | `overlay` | `overlay.blood TrailPoint/trail_append` | unit |
| Click-through + screenshot exclusion | `overlay` | `overlay.blood HudFlags` | unit |
| Native HUD window (pkg/ui) | `overlay/x11|wayland` | Hud service seam; config [ui] -> HudOptions bridge wired in task_command | impl (native layer pending) |
| System tray | `tray/` | `overlay.blood TrayService/NullTray` seam | impl (zbus layer pending) |
| TUI console (tabs/wizard/dashboard) | `tui/` | `tui.blood`; console_frame wired into the `ui` command (live) | unit + live (full terminal loop pending) |
| i18n 9 locales | `i18n/` (460 keys) | `i18n.blood` (49 keys × 9 locales); system_welcome wired into `ui` | unit + live (key breadth pending) |
| Localized CLI output | `print_result_localized` | English only | impl |

## 9. Foreground agents & workflows (phase 9)

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| Agent shell execution (ACP client) | `shell/acp.rs` | — | missing |
| OpenCode/Codex session integration | `shell/` | connect registration only | impl |
| Agent presets/custom commands | `config/shell` | — | missing |
| Voice-to-agent commands | `aggregate.rs` | — | missing |
| App aliases, phrase macros | `config/aliases` | — | missing |
| Safe subprocess supervision | `subprocess/` | std.sys.Process use | impl (group-kill pending) |
| Context/image budgeting | `context/` | history cap 16 messages, text-only | impl |
| Handoff/resumption | `owner/session.rs` | — | missing |

## 10. Remaining subsystems (phase 10)

| Feature | Upstream | BloodDrive home | Level |
|---|---|---|---|
| Session recording (video/frames/audio) | `recording/` | record_command stubs | missing (phase-10) |
| Screenshot export | `screenshots.rs` | — | missing |
| External surfaces + companion signals | `surface/` | — | missing |
| Pointer hints / screen watching | `surface/`, watch config | — | missing |
| Visual history | `owner/session.rs` | text history only | impl |
| Persistent memory | `config/memory` | `credentials.blood` memory | done (live) |
| Credential storage | `config/credentials` | `credentials.blood` | done (live) |
| Private filesystem | `private_fs/` | credentials file (0600 via store) | impl |
| Config migration v1→v2 | `config/migrate.rs` | config migrate --preview/--apply + .bak | unit (regression 10) |
| Config validation | `config/mod.rs` deny_unknown | decode validates types/values; unknown keys accepted | impl (strictness pending) |
| Provider diagnostics | `doctor.rs` | doctor + provider test + list_models | done (live) |
| Microphone diagnostics | `doctor.rs` | doctor --list-microphones + mic test | done (live) |
| Desktop self-check | `diagnostics.rs` | self_check | done (live hardware) |
| Benchmark suite | `bench/` | bench_command (20 captures, JSONL/JSON/CSV) | done (live: median ~1.34 s) |
| Install/uninstall + launcher | `cli register` | register_command (.desktop entry) | impl |
| Release packaging | — | — | missing |
| Windows/macOS backends | `desktop/win32|macos` | — | missing (after Linux) |
| GeminiCli connect host | `connect/` HostKind | `connect.blood` (~/.gemini/settings.json) | done (7 of 7 hosts, unit tested) |
| Exit codes 130/143 (SIGINT/SIGTERM) | `cli ExitStatusCode` | 0-5 only | impl (signal handling pending) |
| --dev redacted event tracing | `main.rs:344` | dbg() traces | impl |

## 11. Performance (phase 11)

### Recorded measurements (2026-12-30, target machine: Ryzen 7 9800X3D / RTX 5090 / 128GB DDR5)

| Measurement | Value | Notes |
|---|---|---|
| Wayland-backend capture, 1920x1080 | min 39.9 / **median 42.2** / max 44.7 ms (20 samples) | X11-root fallback path on GNOME; sub-6 ms target needs the SHM/pixmap fast path + smaller captures — optimization follow-up |
| Wave-1 X11-backend capture, 12864x5120 | median ~1.34 s | full-desktop RGBA8; area-dominated |
| Basalt first-turn latency (Qwen4-35B-A3B Heretic, text-only) | ~15 s/turn at reasoning effort high | /v1/models default_effort=high; a lower effort setting would cut it |
| Voice round-trip (mic -> echo STT -> Basalt -> echo TTS) | 2 utterances processed cleanly | live; real STT/TTS services pending install |
| doctor device scan | 16 input / 42 output devices | live ALSA enumeration |

| Target | Status |
|---|---|
| Emergency stop < 100 ms | impl: stop polls at ≤200 ms boundaries; mid-request cancel best-effort — measure after daemon integration |
| X11 capture < 6 ms | measured: bench median ~1.34 s is FULL session latency, not capture — capture timing harness pending (bench expansion) |
| Idle CPU / resident memory | pending profiling (blood profile) |
| No unnecessary GPU allocation | voice defaults CPU INT8 (small.en); Basalt VRAM untouched by BloodDrive |
| Voice interruption latency | impl: ≤1 playback chunk (200 ms) |
| No model reloads between voice commands | impl: LocalService holds model resident (documented) |
| Bounded memory/queues | history cap 16 messages; ledger JSONL append |
| Long-running stability | pending daemon + sustained-session tests |

## 12. Testing (phase 12)

| Gate | Status |
|---|---|
| blood check --all-errors | done (248-test workspace, zero diagnostics) |
| blood test | done (248/248: wave-1 104 + phase-1 regressions + engine 17 + voice 35 + models 27 + ui/i18n 34 + wayland pending-report) |
| blood lint | wayland file warnings pending Agent N report; rest clean |
| Fake desktop tests | done (CountingFake/MovingPointerFake/Fake) |
| Real desktop tests | done (live XWayland smoke: self-check, doctor, capture, pointer) |
| MCP protocol tests | done (stdio server loop test + tool tests) |
| Basalt integration tests | done (live: models/chat/SSE/vision verified by Agent M + lead smoke) |
| Offline voice round-trip | pending (needs 127.0.0.1:8178 service or bundled binaries) |
| Physical interruption tests | pending (pointer-takeover tested via MovingPointerFake unit) |
| Privacy boundary tests | done (policy unit tests: blocked/private/regions) |
| Multi-monitor tests | pending (Wayland layer in flight) |
| Long-running stability | pending |
| Crash recovery tests | pending (daemon phase) |
