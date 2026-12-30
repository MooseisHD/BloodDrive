# BloodDrive ↔ DeskDive parity and verification matrix

Upstream: [lymvista/DeskDive](https://github.com/lymvista/DeskDive), v0.5.2, licensed
**MIT OR Apache-2.0**. This matrix describes the Blood port; it does not claim full DeskDive
feature parity.

## Completion levels

These levels are cumulative only when their evidence is explicitly named. A mock test is not
hardware verification, and hardware verification is not production readiness.

- **Missing** — no implementation or only an unconnected placeholder.
- **Implemented** — code exists in Blood or the C shims.
- **Compiles** — `blood check` passed for the identified workspace state.
- **Unit tested** — `blood test` covered the implementation in the identified workspace state.
- **Integration tested** — the real binary or real services were exercised in a recorded smoke test.
- **Hardware verified** — the behavior was observed on the target desktop or audio hardware.
- **Production ready** — current integration, hardware, reliability, packaging, and acceptance
  gates all pass. **No BloodDrive subsystem is currently marked production ready.**

## Verification evidence ledger

The last full integrated run recorded for commit `7dd0be3` reported:

- `blood check --all-errors` passed;
- uncached `blood test` passed **383/383** project tests;
- the release build succeeded.

Those results belong to that recorded run. Documentation and packaging edits do not turn them into
proof that every later workspace edit is accepted. The packaging pass separately records shell
syntax, installer, and unit-file checks in `HANDOFF.md`. Its latest Blood test attempt was not green
(386 passed, 1 failed, 2 refused) because of concurrent `daemon.blood` edits; no current full-suite
pass is claimed.

Additional named integration/hardware evidence from the verification log:

- the native X11/XWayland HUD was presented during a real Basalt plan and hidden on exit;
- OpenCode 2.7.0 listed `blooddrive` and `rea` as connected, and `move_cursor` and
  `screen_capture` were called through OpenCode;
- real Piper synthesis and faster-whisper transcription completed the offline voice round trip
  `Hello Blood Drive`;
- scripted first-run and retained `blooddrive ui` consoles accepted `q` and exited successfully.

The GNOME portal inhibition blocker, current region-origin capture, and per-monitor input remain
pending. No production-ready claim is made from the tests or smoke tests above.

## Desktop and platform backends

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| X11 capture, XTEST input, EWMH focus | `desktop_x11.blood`, `blooddrive_x11.c` | Implemented; historical unit, integration, and hardware smoke tests are reported | Re-run on the current workspace; native Wayland windows remain outside plain X11 root capture |
| Fake desktop backend | `desktop_fake.blood` | Implemented; historical unit and Fake-backend integration coverage | Keep pointer-following and takeover regressions in the current suite |
| GNOME ScreenCast portal capture | `desktop_wayland.blood`, `blooddrive_portal.c` | Implemented; historical unit tests and one pre-region-refactor live run consumed three streams | Reconnect, denial/closure recovery, inhibition cleanup, and current region capture need hardware verification |
| Region-origin capture and cropping | `desktop_wayland.blood`, `blooddrive_portal.c` | **Implemented; not live-verified** | Verify full desktop and every monitor region after the refactor, including negative origins and gaps |
| Portal RemoteDesktop input | `desktop_wayland.blood`, `blooddrive_portal.c` | Implemented Notify keyboard/pointer/axis paths | Independent click, move, drag, scroll, and type acceptance on every monitor |
| GNOME session inhibition recovery | `blooddrive_portal.c` | Implemented process-exit `Close` cleanup | GNOME inhibits new RemoteDesktop sessions while earlier sessions remain live; repeated-session and restart behavior is unverified |
| KWin ScreenShot2 capture | `desktop_wayland.blood` | Implemented seam/fallback; portal path is used on GNOME | KWin-specific live capture remains unverified |
| Wayland monitor enumeration | `desktop_wayland.blood` | Implemented; enumeration was reported live | Multi-monitor acceptance remains pending |
| AT-SPI semantic tree | `desktop_wayland.blood`, native AT-SPI shim | Parser and focused-entry tests reported; live semantic discovery pending | Accessibility tree and focused-entry hardware evidence |
| Window geometry, passive observation, preflight | `desktop.blood` types only | Partial type scaffolding; workflows missing | Target checks, hit-testing, and passive observation |
| Capture exclusion and intervention capabilities | `desktop.blood`, `overlay.blood` | Partial flags/domain model | Native backend enforcement and visible intervention UI |

## Control, policy, and execution

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| Run/plan/guide task kinds | `control.blood` | Implemented; historical regression and Basalt plan smoke tests | Current end-to-end acceptance |
| Capture → brain → act loop | `control.blood` | Implemented; historical model smoke tests | Multi-step real-desktop task |
| Plan/Guide never inject input | `control.blood` | Implemented with regression coverage reported | Re-run against current integration |
| Ownership, claims, holds, permissions, confirmation gates | `engine.blood`, `control.blood` | Implemented; historical unit/regression coverage | Route every MCP/daemon mutation through the engine; genuine local approval remains to be accepted |
| Blocked/private apps and regions | `policy.blood` | Implemented; historical policy regression tests | Fail-closed window identity and live region enforcement |
| Pointer/user takeover | `control.blood`, `engine.blood` | Implemented; pointer-takeover fix and regression coverage are in progress | Add/run the pointer-following fake regression and verify actual GNOME takeover, including mid-task stopping |
| Semantic actions and receipts | `mcp_server.blood`, `control.blood` | Partial tool/action support | In-session semantic actions and rich receipts |
| Local `/remember` and `/reset_session` commands | — | Missing | Control-gate command handling |
| Full session lifecycle and reset taxonomy | `control.blood` | Partial state machine | Align lifecycle, pause causes, and full reset semantics with upstream |

## Models, voice, and local AI

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| Provider resolution and five routing roles | `models.blood`, `config.blood` | Implemented; historical unit tests | Decide/motor/verify use in the actual loop and failover |
| OpenAI-compatible, DeepSeek, Ollama, Gemini kinds | `models.blood` | Implemented; historical stub/unit coverage | Live provider acceptance beyond Basalt |
| Basalt loopback chat, SSE, vision, discovery | `models.blood` | Implemented; historical hardware smoke tests reported | Re-run after current model-loop integration |
| Vision resizing | `models.blood` | Implemented image/PNG helpers and outgoing-request application | Production latency and coordinate acceptance |
| Resident local STT/TTS and cancellation seams | `voice.blood`, `audio.blood` | Implemented; real offline Piper/faster-whisper round trip verified | Physical microphone/speaker, microphone reconnect, and mid-task interruption acceptance |
| Echo STT/TTS | `voice.blood` | Test stand-in only | Must not be presented as speech recognition or synthesis |
| VAD, wake words, push-to-talk, emergency phrases | `voice.blood` | Implemented; historical synthetic/unit coverage | Real spoken barge-in and mid-task stop |
| Realtime and additional provider adapters | — | Missing | Responses, Anthropic, decisions, Gemini Live, OpenAI Realtime, Qwen Omni |
| Pricing and cost accounting | `telemetry.blood` | Placeholder/partial ledger | Real provider tariffs and pricing |

## MCP, daemon, hosts, and automation

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| Stdio MCP server and desktop tools | `mcp_server.blood` | Implemented; historical `tools/list` and capture smoke tests | Full response-envelope and workflow parity |
| Host registration | `connect.blood` | Implemented; historical registration tests; OpenCode 2.7.0 live discovery/registration reported | Backup/rollback and live discovery verification for remaining hosts/presets |
| Resident daemon start/stop/status/logs | `daemon.blood`, `main.blood` | Implemented; historical isolated-data-directory smoke test | Current integration and sustained-session testing |
| Unix-socket IPC and multi-client behavior | `daemon.blood`, `host.blood` | Implemented/partial; protocol work remains in progress | Multiple clients, persistent sessions, crash recovery, runtime locks |
| Foreground agent shell and subprocess supervision | — | Missing/partial process support | Agent launch, ACP client, group-kill supervision, context handoff |
| Session events and persistent memory | `telemetry.blood`, `credentials.blood` | Partial scaffolding | Event projection, retention, pricing, and live event streaming |

## UI, i18n, packaging, and remaining subsystems

| Feature | Blood home | Current status | Remaining gap |
|---|---|---|---|
| HUD domain and layout | `overlay.blood` | Domain/layout implemented; native X11/XWayland HUD integration and hardware smoke verified during a real Basalt plan | Tray and native `wl_surface` remain; re-check after later edits |
| Guide annotations and visible HUD states | `overlay.blood` | Domain implemented; visible rendering missing | Hardware-verified annotations and exclusion |
| Interactive TUI console | `tui.blood` | Core/static frame and scripted first-run/retained-console smoke tests | Full interactive terminal loop, wizard, and settings acceptance |
| i18n catalog | `i18n.blood` | Implemented catalog; historical unit tests | Complete translations and localized CLI output |
| Recording, screenshot export, external surfaces | — | Partial implementation in the current source | Opt-in recording/export and companion signals need live acceptance |
| Windows and macOS backends | — | Missing | Native backend implementations and hardware tests |
| Installation and release packaging | `install.sh`, `blooddrive.service`, `README.md` | User install/uninstall, config backup, dependency detection, release/check commands, and service unit added; shell/installer smoke checks passed | Packaged third-party notice review and end-to-end acceptance remain; not production ready |
| Cross-platform acceptance | — | Linux-first; Windows/macOS missing | Target-hardware and release acceptance |

## Acceptance gates

A subsystem may move to **production ready** only after all of the following are true for the
same current workspace:

1. `blood check --all-errors`, `blood test`, and lint pass.
2. The real binary builds and the relevant CLI/MCP/daemon paths pass integration tests.
3. X11, GNOME Wayland, audio, and multi-monitor behavior pass target-hardware checks.
4. Portal reconnect/inhibition, denial/closure, and region capture pass after the region refactor.
5. Real STT/TTS, mid-task cancellation, local confirmation, and config preservation pass acceptance.
6. Release packaging, installer/uninstall behavior, and upstream third-party notices are reviewed.

The current GNOME portal inhibition blocker and the unverified region refactor prevent a
general production-ready claim.
