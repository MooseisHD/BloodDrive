# DeskDive → BloodDrive feature checklist

BloodDrive is an **in-progress** port of [lymvista/DeskDive](https://github.com/lymvista/DeskDive)
(Rust) to Blood. This checklist records implementation separately from verification. See
[PARITY.md](PARITY.md) for the authoritative completion levels and evidence requirements.

**Status terms:** `implemented` means code exists; `unit tested`, `integration tested`, and
`hardware verified` require the named evidence; `production ready` requires all acceptance gates.
No subsystem is currently production ready. No build or test was run for this documentation
update.

## Core agent loop

| DeskDive module | BloodDrive home | Implementation state | Verification / remaining work |
|---|---|---|---|
| `desktop/` types and geometry | `desktop.blood` | Implemented | Historical unit coverage; current compile/test status not re-established |
| `desktop/x11/` capture and input | `desktop_x11.blood`, `blooddrive_x11.c` | Implemented | Historical X11 hardware smoke; native Wayland-window limitation remains |
| `desktop/fake/` | `desktop_fake.blood` | Implemented | Historical deterministic tests; pointer-takeover regression must remain current |
| `config/` schema, persistence, migration | `config.blood`, `credentials.blood` | Implemented/partial | Atomic preservation changes exist; unknown-key and migration review remains |
| `models/` routing and brain chat | `models.blood` | Implemented/partial | Basalt smoke history; role use, streaming, failover, and provider acceptance remain |
| `control/` task kinds and agent loop | `control.blood` | Implemented | Historical plan/guide regressions; current multi-step acceptance remains |
| `control/owner`, `authority`, `gate`, `hold`, `motion`, `block`, `lineage`, `policy`, `validation`, `claim`, `instant`, `canvas`, `native`, `execution`, `work` | `control.blood`, `engine.blood`, `policy.blood` | Implemented/partial | Connect all MCP/daemon mutations; genuine local confirmation and fail-closed identity remain |
| `cli/` | `cli.blood` | Implemented | Positional prompt syntax documented; current parser/integration tests need a fresh run |
| `doctor.rs`, `diagnostics.rs` | `doctor.blood` | Implemented/partial | Re-run real desktop and provider diagnostics |
| `main.rs` dispatch | `main.blood` | Implemented | Contains pre-existing uncommitted integration changes at documentation review; verify before release |
| `logging/` | `logging.blood` | Implemented | Current integration check pending |
| Runtime, screenshot, frame, and UI helper modules | `main.blood` and helpers | Partial | Record/export and native UI integration remain |

## Interaction

| DeskDive module | BloodDrive home | Implementation state | Verification / remaining work |
|---|---|---|---|
| `overlay/` | `overlay.blood` | Domain implemented | Native HUD window, tray, and visible Guide annotations remain |
| `tui/` | `tui.blood` | Core/static frame implemented | Interactive console and settings remain |
| `audio/` | `audio.blood` | Implemented/partial | Real STT/TTS hardware and reconnect acceptance remain |
| `mcp/`, `mcp.rs` | `mcp_server.blood` | Implemented/partial | Historical 14-tool and capture smoke; full protocol parity remains |
| `connect/` | `connect.blood` | Implemented/partial | Backup/rollback and live host discovery remain |
| Linux session detection | `session.blood` | Implemented | Current X11/Wayland/headless integration check pending |

## Platform and persistence

| DeskDive module | BloodDrive home | Implementation state | Verification / remaining work |
|---|---|---|---|
| `daemon/` | `daemon.blood` | Implemented/partial | Multi-client, recovery, locks, and sustained-session acceptance remain |
| `host/` | `host.blood` | Implemented/partial | Observe tokens, receipts, and persistent sessions remain |
| `desktop/wayland/` | `desktop_wayland.blood`, `blooddrive_wayland.c`, `blooddrive_portal.c` | Implemented/partial | See the GNOME blocker below; per-monitor input is unverified |
| `desktop/macos`, `desktop/win32` | — | Missing | Native backends and hardware tests |
| `desktop/semantic/` | — | Missing | AT-SPI tree and focused-entry evidence |
| `desktop/preflight/` | `desktop.blood` types only | Missing workflow | Target stability checks before dispatch |
| `surface/` | — | Missing | Surface bindings and gestures |
| `recording/` | — | Missing | Recording start/stop/status |
| `telemetry/`, `session_events/` | `telemetry.blood` | Partial | Event projection, retention, pricing, and live stream |
| `shell/`, `subprocess/` | Process support in `main.blood` | Missing/partial | Foreground agents, ACP, supervision, and handoff |
| `i18n/` | `i18n.blood` | Catalog implemented | Complete translations and localized CLI output |
| `context/` | `control.blood`, `engine.blood` | Partial | Context budgeting and receipts |
| `private_fs/` | `credentials.blood` store | Partial | Private filesystem sandbox |
| `tray/` | `overlay.blood` seam | Missing native layer | KDE tray integration |
| `bench/` | `main.blood` command | Implemented/partial | Current capture/model benchmark acceptance |
| KWin/XDG/focus/driver/geometry extras | `desktop*.blood`, `policy.blood` | Partial | Native focus, viewport, registration, and geometry integration |

## GNOME Wayland blocker and region refactor

- GNOME inhibits new RemoteDesktop sessions while earlier sessions remain live. The C shim has
  process-exit session cleanup, but repeated creation and reconnect behavior are not hardware
  verified.
- One historical live run consumed three portal streams and produced changing, non-black
  full-desktop MCP PNGs. That result was recorded **before the region refactor**.
- Region-origin capture, stream cropping/compositing, and pointer-stream selection are
  implemented but **not live-verified**.
- Independent clicks, movement, dragging, scrolling, and typing still need acceptance on every
  scaled or rotated monitor.
- Portal denial, closure, stale restore tokens, and reconnection need failure-path testing.

## Quality gates

These are release gates, not claims that the current workspace has passed them:

- [ ] `blood check --all-errors` passes on the current integrated workspace.
- [ ] `blood test` passes, including pointer-following takeover and config-preservation regressions.
- [ ] `blood lint` passes without undocumented seams.
- [ ] The integration lead builds the binary successfully.
- [ ] `blooddrive self-check` and `blooddrive doctor` pass on the target desktop.
- [ ] GNOME portal capture, reconnect, inhibition cleanup, and every monitor region pass hardware tests.
- [ ] Real STT/TTS, spoken interruption, local confirmation, and config preservation pass acceptance.
- [ ] Release packaging and third-party notices are reviewed.

## Current integration handoff

- Control, cancellation, permissions, configuration, voice, daemon, MCP, and OpenCode workstreams
  remain active; their source changes must be integrated before acceptance.
- EchoSTT is a test stand-in, not real speech recognition.
- HUD and tray do not provide native visible rendering; the TUI is not a complete interactive console.
- Earlier `done`, `live-verified`, and test-count claims in older document revisions were not
  treated as current evidence.
- Licensing and attribution files have been added; upstream links and positional-prompt examples
  have been corrected.
