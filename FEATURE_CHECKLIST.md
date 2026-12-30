# DeskDive-Blood feature checklist

Full port of [lymvista/DeskDive](https://github.com/lymvista/blooddrive) (Rust) to Blood.
Every Rust module maps to a Blood home below. Status: `done` / `in progress` / `planned`.

## Core (phase 1) — agent loop

| Rust module | Blood home | Features | Status |
|---|---|---|---|
| `desktop/` (types, geometry) | `desktop.blood` | Rect, NormPoint, MonitorInfo, PointerState, WindowInfo, MouseButton, Primitive, InputEvent/Kind/Source, Frame, CaptureRequest, Receipt, Capabilities, DesktopError, capture_bounds | done |
| `desktop/x11` (capture+input) | `desktop_x11.blood` + `blooddrive_x11.c` | X11 root-window capture (RGBA8), XTEST move/click/key/type/wheel, release_all, pointer query, EWMH foreground title | done (phase-1 scope) |
| `desktop/fake` | `desktop_fake.blood` | deterministic test/headless backend | done |
| `config/` (schema, TOML) | `config.blood` | v2 schema: providers, routing (5 roles), control, ui, privacy subset; defaults; decode/encode; load/save | done |
| `config/credentials`, `config/memory` | `credentials.blood` | env file, credentials store, profile memory | done |
| `config/aliases`, `config/shell`, `config/legacy`, `config/migrate`, `config/policy`, `config/persist` | `config.blood` (later) | app aliases, shell profiles, v1 migration, block policy | planned |
| `models/` (routing, brain) | `models.blood` | provider kinds (openai-compatible/deepseek/ollama/gemini), brain chat w/ vision, ModelError, role resolution | done |
| `models/speech`, `voice_output`, `aggregate`, `catalog`, `decider`, `exchange`, `motor`, `verify`, `wire` | `models.blood` + later files | STT/TTS, decider, motor, verify, speech events | planned |
| `control/` (TaskKind, loop) | `control.blood` | run/plan/guide, action parse from model JSON, capture→brain→act loop, limits, TaskFinish | done |
| `control/owner`, `authority`, `gate`, `hold`, `motion`, `block`, `lineage`, `policy`, `validation`, `claim`, `instant`, `canvas`, `native`, `execution`, `work` | `control.blood` + later | grants/leases, Confirm gates, held inputs, eased motion, workflows, policy | planned |
| `cli/` | `cli.blood` | @derive(cli.Command): run/plan/guide/mcp/self-check/doctor/config/provider/credential/memory/session/stop/record/connect/usage/history/ui | done |
| `doctor.rs`, `diagnostics.rs` | `doctor.blood` | self-check (capture/HUD/input), doctor (config, providers, audio, routes) | done |
| `main.rs` | `main.blood` | dispatch, exit codes, JSON/text output | done |
| `logging/` | `logging.blood` | level+domain overrides, text/jsonl, file rotation | done |
| `runtime_scope.rs`, `utc.rs`, `decimal.rs`, `interactive.rs`, `headless.rs`, `screenshots.rs`, `frame.rs`, `ui_copy.rs` | `main.blood`/helpers | runtime paths, exit codes, interactive stdio | planned |

## Interaction (phase 2)

| Rust module | Blood home | Features | Status |
|---|---|---|---|
| `overlay/` | `overlay.blood` | floating HUD: pill, canvas annotations, panels, skins, anchors, styles, scaling | planned |
| `tui/` | `tui.blood` | terminal console (pkg/tui): tabs, panels, input | planned |
| `audio/` | `audio.blood` | mic capture, playback, wake words, ASR events, audio topology | done |
| `mcp/`, `mcp.rs` | `mcp_server.blood` | stdio MCP server (pkg/mcp): screen_capture, click, type, key, scroll tools | done |
| `connect/` | `connect.blood` | register/disconnect: claude-code, codex, opencode, cursor, antigravity, github-copilot | done |
| `session.rs` (Linux) | `session.blood` | session detection: XDG_SESSION_TYPE, X11/Wayland probe, --session, --forget-session | done |

## Platform & persistence (phase 3)

| Rust module | Blood home | Features | Status |
|---|---|---|---|
| `daemon/` | `daemon.blood` | resident daemon, IPC server/client, start/stop/status/logs | planned |
| `host/` | `host.blood` | IpcHost, ClientId, PostAction, SubmitOptions, ShellRoute | planned |
| `desktop/wayland`, `desktop/macos`, `desktop/win32` | backends | Wayland (xdg-shell + input), macOS (CoreGraphics/CPAL), Windows (Win32/UIA) | planned |
| `desktop/semantic` (AT-SPI) | `desktop_semantic.blood` | accessibility tree, focused-entry evidence | planned |
| `desktop/preflight` | in `desktop_x11.blood` | target stability checks before dispatch | planned |
| `surface/` | `surface.blood` | SurfaceBinding, gestures, kinds | planned |
| `recording/` | `recording.blood` | session recording (video/frames), record start/stop/status | planned |
| `telemetry/` | `telemetry.blood` | JSONL ledger, usage/cost summary, history | planned |
| `shell/`, `subprocess/` | `shell.blood` | foreground agent CLIs (codex etc.), process spawn | planned |
| `i18n/` | `i18n.blood` | 8 locales, MsgKey catalog | planned |
| `context/` | `context.blood` | context capabilities, receipts, budgets | planned |
| `session_events/` | `session_events.blood` | session event stream | planned |
| `private_fs/` | `private_fs.blood` | private file sandbox | planned |
| `tray/` | `tray.blood` | KDE tray (zbus) | planned |
| `bench/`, `bench.rs` | `bench.blood` | capture/model benchmarks, JSONL/JSON/CSV reports | planned |
| `desktop/kwin`, `desktop/xdg`, `desktop/focus`, `desktop/index`, `desktop/driver`, `desktop/viewport`, `desktop/geometry` extras | per module | KWin Wayland perms, XDG, focus ranking, window index | planned |

## Quality gates

- `blood check` clean after every module
- `blood test` all green (unit + Fake-backend integration + stub-HTTP model tests)
- `blood lint` clean; `blood build` produces a stripped binary
- `blooddrive self-check` and `blooddrive doctor` pass on a real X11 session

## Wave 3 — full-parity workstreams (see WAVE3.md + PARITY.md)

| Module | Blood file(s) | Status |
|---|---|---|
| Shared control engine (phase 2: ownership, claims, gates, holds, motion, validation, lineage, bounded execution, double-Escape) | `engine.blood` | unit tested (17); integration seams documented |
| Local voice (phase 3: STT local-service + bundled whisper, TTS local/piper/flite, VAD, wake, PTT, emergency stop, recovery) | `voice.blood` | unit tested (35); config mapping wired |
| Models/Basalt (phase 5: normalization, keyless loopback, resize, streaming SSE, discovery, caps, retry, prompt cache) | `models.blood` | unit tested (27) + hardware verified against live Basalt |
| Wayland backend (phase 4: wlr-screencopy capture, portal/KWin seams, XTEST input, honest capabilities) | `desktop_wayland.blood` + `blooddrive_wayland.c` + `blooddrive_portal.c` | unit tests + live GNOME portal capture verified on 3 streams; per-monitor input acceptance still pending |
| Overlay HUD domain (phase 8: anchors, styles, skins, annotations, states, trails, shortcuts) | `overlay.blood` | unit tested; native pkg/ui layer = seam |
| TUI console core (phase 8: tabs, wizard, dashboard, render core) | `tui.blood` | unit tested; terminal loop = seam |
| i18n (9 locales × 49 keys) | `i18n.blood` | unit tested |
| Policy enforcement (defects 8/9: blocked/private apps, blocked regions, MCP parity) | `policy.blood` | unit tested + live smoke |
| Phase-1 critical defects 1–12, 15, 16 | control/main/cli/mcp/doctor/config | regression-tested + live-verified |

Completion levels per feature: see `PARITY.md` (the authoritative matrix).

## Wave-3 integration updates (lead)

- Voice pipeline integrated: `--voice` flag on run/plan/guide (12 engine combos),
  live-verified (mic -> echo STT -> Basalt brain -> echo TTS), push-to-talk,
  emergency-stop phrases, partial-transcript fallback, cancel-on-stop.
- Engine HoldRegistry wired into the session loop (held keys/buttons per action,
  turn-end hold report); `run_bounded_turn` remains the documented composition seam.
- Doctor reports provider capabilities (probe_caps + list_models).
- `ui` command: i18n welcome + TUI console frame + session (live-verified).
- HUD options bridge: config [ui] -> overlay.HudOptions in task_command.
- Lint: 2 accepted documented seams remain (engine.run_bounded_turn,
  models.brain_chat_stream); everything else resolved.
