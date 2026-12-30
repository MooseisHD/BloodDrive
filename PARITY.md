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

Statuses below distinguish implementation from the historical evidence quoted in `CHUNKS.md` and
older handoff reports. No build or test command was run for this documentation update. Evidence
from an earlier commit does not verify the current workspace.

## Desktop and platform backends

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| X11 capture, XTEST input, EWMH focus | `desktop_x11.blood`, `blooddrive_x11.c` | Implemented; historical unit, integration, and hardware smoke tests are reported | Re-run on the current workspace; native Wayland windows remain outside plain X11 root capture |
| Fake desktop backend | `desktop_fake.blood` | Implemented; historical unit and Fake-backend integration coverage | Keep pointer-following and takeover regressions in the current suite |
| GNOME ScreenCast portal capture | `desktop_wayland.blood`, `blooddrive_portal.c` | Implemented; historical unit tests and one pre-region-refactor live run consumed three streams | Reconnect, denial/closure recovery, and current region capture need hardware verification |
| Region-origin capture and cropping | `desktop_wayland.blood`, `blooddrive_portal.c` | **Implemented; not live-verified** | Verify full desktop and every monitor region after the refactor |
| Portal RemoteDesktop input | `desktop_wayland.blood`, `blooddrive_portal.c` | Implemented Notify keyboard/pointer/axis paths | Independent click, move, drag, scroll, and type acceptance on every monitor |
| GNOME session inhibition recovery | `blooddrive_portal.c` | Implemented process-exit `Close` cleanup | GNOME inhibits new RemoteDesktop sessions while earlier sessions remain live; repeated-session and restart behavior is unverified |
| KWin ScreenShot2 capture | `desktop_wayland.blood` | Implemented seam/fallback; portal path is used on GNOME | KWin-specific live capture remains unverified |
| Wayland monitor enumeration | `desktop_wayland.blood` | Implemented; enumeration was reported live | Multi-monitor acceptance remains pending |
| AT-SPI semantic tree | — | Missing | Accessibility tree and focused-entry evidence |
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
| Vision resizing | `models.blood` | Implemented image/PNG helpers | Apply `vision_max_edge` to the actual outgoing request |
| Resident local STT/TTS and cancellation seams | `voice.blood`, `audio.blood` | Implemented; latest workstream is not hardware accepted | Real microphone/speaker verification and microphone reconnect |
| Echo STT/TTS | `voice.blood` | Test stand-in only | Must not be presented as speech recognition or synthesis |
| VAD, wake words, push-to-talk, emergency phrases | `voice.blood` | Implemented; historical synthetic/unit coverage | Real spoken barge-in and mid-task stop |
| Realtime and additional provider adapters | — | Missing | Responses, Anthropic, decisions, Gemini Live, OpenAI Realtime, Qwen Omni |
| Pricing and cost accounting | `telemetry.blood` | Placeholder/partial ledger | Real provider tariffs and pricing |

## MCP, daemon, hosts, and automation

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| Stdio MCP server and desktop tools | `mcp_server.blood` | Implemented; historical `tools/list` and capture smoke tests | Full response-envelope and workflow parity |
| Host registration | `connect.blood` | Implemented; historical registration tests | Backup/rollback and live discovery verification |
| Resident daemon start/stop/status/logs | `daemon.blood`, `main.blood` | Implemented; historical isolated-data-directory smoke test | Current integration and sustained-session testing |
| Unix-socket IPC and multi-client behavior | `daemon.blood`, `host.blood` | Implemented/partial; protocol work remains in progress | Multiple clients, persistent sessions, crash recovery, runtime locks |
| Foreground agent shell and subprocess supervision | — | Missing/partial process support | Agent launch, ACP client, group-kill supervision, context handoff |
| Session events and persistent memory | `telemetry.blood`, `credentials.blood` | Partial scaffolding | Event projection, retention, pricing, and live event streaming |

## UI, i18n, and remaining subsystems

| Feature | Blood home | Current status | Remaining gap |
|---|---|---|---|
| HUD domain and layout | `overlay.blood` | Implemented domain/layout; historical unit tests | Native `pkg/ui` rendering and tray |
| Guide annotations and visible HUD states | `overlay.blood` | Domain implemented; visible rendering missing | Hardware-verified annotations and exclusion |
| Interactive TUI console | `tui.blood` | Core/static frame implemented | Interactive terminal loop, wizard, and settings |
| i18n catalog | `i18n.blood` | Implemented catalog; historical unit tests | Complete translations and localized CLI output |
| Recording, screenshot export, external surfaces | — | Missing | Opt-in recording/export and companion signals |
| Windows and macOS backends | — | Missing | Native backend implementations and hardware tests |
| Installation, release packaging, cross-platform acceptance | `main.blood` registration seam only | Incomplete | Packaging, launcher validation, and end-to-end acceptance |

## Acceptance gates

A subsystem may move to **production ready** only after all of the following are true for the
same current workspace:

1. `blood check --all-errors`, `blood test`, and lint pass.
2. The real binary builds and the relevant CLI/MCP/daemon paths pass integration tests.
3. X11, GNOME Wayland, audio, and multi-monitor behavior pass target-hardware checks.
4. Portal reconnect/inhibition, denial/closure, and region capture pass after the region refactor.
5. Real STT/TTS, mid-task cancellation, local confirmation, and config preservation pass acceptance.
6. Release packaging and upstream third-party notices are reviewed.

The current GNOME portal inhibition blocker and the unverified region refactor prevent a
general production-ready claim.
