# DeskDive → BloodDrive feature checklist

BloodDrive is an **in-progress** port of [lymvista/DeskDive](https://github.com/lymvista/DeskDive)
(Rust) to Blood. This checklist records implementation separately from verification. See
[PARITY.md](PARITY.md) for the authoritative completion levels and evidence requirements.

**Status terms:** `implemented` means code exists; `unit tested`, `integration tested`, and
`hardware verified` require the named evidence; `production ready` requires all acceptance gates.
No subsystem is currently production ready.

## Capture and dispatch optimization milestone — `5634284`

- Shared one AT-SPI observation snapshot with a 100 ms discovery budget, reusable dynamic MCP response buffers, TTL-based delivered-observation compaction, coalesced portal leases, row-copy composition fast paths, and a native zlib PNG encoder with Sub/Up filtering.

- **685/685** uncached tests, compiler checks, **0** lint findings, and checksum-matched release
  installation passed. The on-demand daemon now owns the single combined portal session for all
  desktop operations; probes do not trigger consent, leases prevent idle cleanup during calls, and
  stop-file cancellation keeps shutdown responsive.
- Unlocked GNOME passed three-stream capture, sequential/concurrent MCP reuse, idle shutdown, a real
  OpenCode/Basalt observation/move task, and genuine HUD approval of a mixed-scale drag. The DP-3
  endpoint was `(3072,2724)` in X11 root coordinates; an unapproved timeout failed closed.
- A complete final benchmark has not finished; the saved report is partial and is not acceptance
  evidence. Native ASan is environment-blocked by the missing `libclang_rt.asan` runtime. Physical
  speaker, voice recovery, HUD exclusion, recording,
  and extended stability remain open. No subsystem is production ready.

## Earlier integrated candidate — `f7b76b1` (historical)

The current Blood 0.0.28 integrated candidate `f7b76b1` (parity integration `acf3163`, AT-SPI
timeout fix `3500f6f`, restart finalization `f7b76b1`) passed `blood check --all-errors`, **678/678** uncached project tests with
**0 skipped**, completed a release build and user installation, and reported **0 lint findings** under
the documented allowances in `blood-lint.json`. Source and installed binary SHA-256 match at
`4f058edddb3e237e136802285c6d8e105f3e0464b73ba809d8ae6ff0f4bd4d01`. The installed MCP catalog has
**21 tools**. On-demand MCP smoke, **100/100** stop cycles with **500/500** refusals, **100/100**
capture-cancellation cycles, **50/50** SIGKILL recovery cycles, and native/ASan/UBSan/Valgrind gates
passed. The final 120-second mixed soak completed **97/97 cycles with zero failures** (peak
**3,566,940 KiB RSS**, **39 FDs**, **2 workers**); evidence:
`/tmp/opencode/blooddrive-mixed-soak-751273.jsonl`.
Earlier unlocked self-check captured **1920x1080**; the final locked run failed capture after three
attempts and the lock was not toggled. Targeted acceptance/platform tests passed their **52/52**
baseline. Item 29 passes through a real isolated daemon lifecycle; item 30 remains the intentional
Windows/macOS failure and items 31–35 remain hardware-pending. Earlier 0.0.26/0.0.28 runs remain
historical evidence only. Packaging shell and installer checks are recorded in [HANDOFF.md](HANDOFF.md).

## Linux parity integration and remaining gaps — 2026-12-31

- `acf3163` integrates MCP action/update/workflow unions and modern discovery/metadata/state handles;
  workflow checkpoint/review receipts; client-scoped observation freshness and SHA-256 hashes;
  physical evdev takeover and 350 ms double-Escape; condition-driven Watch and spending guards;
  offline wake enforcement, streaming STT/TTS and voice-output settings; foreground-agent supervision;
  Ollama NDJSON streaming; atomic credentials; and recording stop/finalization/audio retry.
- `3500f6f` bounds native AT-SPI initialization and tree walking, returning an honest unavailable
  result instead of a roughly 25-second stall. Live semantic targeting remains hardware-pending.
- Remaining code gaps: managed `desktop='required'` shell attachment and relay routes, persistent
  multi-prompt conversation sidecars, XInput2/32-bit evdev layouts, remote visual decider inference,
  native HUD `include_hud` propagation, true RandR output names/foreground-window bounds, and upstream
  semantic-query/view-normalized/scoped hold-release/JPEG/budget/owner-review subsets.
- GNOME portal authorization/reconnect, target-monitor placement/capture exclusion, physical audio,
  multi-monitor input, native confirmations, and live performance targets remain hardware-pending.
  Windows/macOS remain deferred and no subsystem is production ready.

## Native controller milestone — `519785c` / `507077c` / `56c46f1` / `617e1a7`

- Real interactive pill and 11-tab panel are implemented in X11/XWayland with Xft bold text and an
  Xlib fallback. Buttons emit intents to the shared execution/control plane; no control is a mock.
- Whole-pill dragging works from buttons and padding. Position persists across restart and monitor
  changes. XRandR placement handles actual X11 roots, rotation, fractional scaling, and negative
  origins. Expand/Close preserves the previous application's X input focus.
- First-run setup discovers Basalt models and atomically saves provider/model/voice/HUD settings.
  The real profile routes brain/decide/speech to `basalt`/`mistral` and marks onboarding complete.
- Provider discovery supports Basalt/OpenAI and Ollama catalog shapes. Real role-specific inference
  tests pass, provider renames preserve routes, and bound providers cannot be removed.
- Daemon IPC v2 adds typed desktop operations and prompt-scoped local approval. Native confirmation
  fails closed on stale answers, Stop, Pause, timeout, and missing runtime state.
- Stop exits the HUD and service cleanly; persistent ALSA playback and retained conversation history
  support multi-turn voice interaction. Explicit DP-4 targeting fixed Steam profile input.
- Historical 0.0.26 verification: **524/524** uncached tests, **0** lint findings, clean compiler/native checks,
  release build, installer checks, and **52/52** acceptance/platform harness cases with the documented
  two failures and five hardware-pending entries. Real panel Plan execution completed with
  `applied: 0`; OpenCode shows `blooddrive` and `rea` connected.
- Still not production ready: native `wl_surface`, KDE tray, verified Wayland capture exclusion,
  resident task/voice executors, full-desktop performance, multi-client sleep/wake, and Windows/macOS.

## Core agent loop

| DeskDive module | BloodDrive home | Implementation state | Verification / remaining work |
|---|---|---|---|
| `desktop/` types and geometry | `desktop.blood` | Implemented | Historical unit coverage; current compile/test status must be re-established for later edits |
| `desktop/x11/` capture and input | `desktop_x11.blood`, `blooddrive_x11.c` | Implemented | Historical X11 hardware smoke; native Wayland-window limitation remains |
| `desktop/fake/` | `desktop_fake.blood` | Implemented | Historical deterministic tests; pointer-takeover regression must remain current |
| `config/` schema, persistence, migration | `config.blood`, `credentials.blood` | Implemented/partial | BloodDrive profile directories, boundaries/privacy preservation, and memory/credential regressions pass; migration review remains |
| `models/` routing and brain chat | `models.blood` | Implemented/partial | Basalt smoke history; role use, streaming, failover, and provider acceptance remain |
| `control/` task kinds and agent loop | `control.blood` | Implemented | Historical plan/guide regressions; current multi-step acceptance remains |
| `control/owner`, `authority`, `gate`, `hold`, `motion`, `block`, `lineage`, `policy`, `validation`, `claim`, `instant`, `canvas`, `native`, `execution`, `work` | `control.blood`, `engine.blood`, `policy.blood`, `mcp_server.blood` | Implemented/partial | MCP stop/resume and blocked-action regressions pass; shared engine authority, genuine local confirmation, and fail-closed identity remain |
| `cli/` | `cli.blood` | Implemented | Positional prompt syntax documented; current parser/integration tests need a fresh run |
| `doctor.rs`, `diagnostics.rs` | `doctor.blood` | Implemented/partial | Re-run real desktop and provider diagnostics |
| `main.rs` dispatch | `main.blood` | Implemented | Verify the integrated dispatch before release; no source edit was made in the packaging pass |
| `logging/` | `logging.blood` | Implemented | Current integration check pending |
| Runtime, screenshot, frame, and UI helper modules | `main.blood` and helpers | Partial | Record/export and native UI integration remain |

## Interaction

| DeskDive module | BloodDrive home | Implementation state | Verification / remaining work |
|---|---|---|---|
| `overlay/` | `overlay.blood`, `blooddrive_hud.c`, `tui.blood` | Interactive pill/panel, persistent dragging, Xft text, live settings, focus restoration, native Guide canvas, and Automation recording controls implemented; native tray/Wayland slices have focused tests | MCP annotation publishing/shape fidelity and target-hardware capture exclusion remain unverified |
| `tui/` | `tui.blood` | Persistent Basalt discovery, first-run setup, atomic save, and reload verified on the real profile | Full daemon-backed terminal loop and remaining settings acceptance remain |
| `audio/` | `audio.blood`, `voice.blood` | Implemented offline wake enforcement, streaming STT/TTS, voice-output routing, and cancellation seams | Real offline Piper/faster-whisper history is verified; physical microphone/speaker, sentence-level engine synthesis, and mid-task interruption remain |
| `mcp/`, `mcp.rs` | `mcp_server.blood` | Implemented 21-tool catalog, action/update/workflow unions, modern discovery/state handles, IPC/idempotency, and observation receipts | Semantic-query/view-normalized/scoped hold-release/JPEG/budget/owner-review and remaining host protocol parity remain |
| `connect/` | `connect.blood` | Implemented/partial | OpenCode 2.7.0 showed live registration/discovery; backup/rollback and remaining host presets need verification |
| Linux session detection | `session.blood` | Implemented | Current X11/Wayland/headless integration check pending |

## Platform and persistence

| DeskDive module | BloodDrive home | Implementation state | Verification / remaining work |
|---|---|---|---|
| `daemon/` | `daemon.blood` | Implemented/partial | Multi-client, recovery, locks, and sustained-session acceptance remain |
| `host/` | `host.blood` | Implemented/partial | Observe tokens, receipts, and persistent sessions remain; OpenCode tool calls were verified |
| `desktop/wayland/` | `desktop_wayland.blood`, `blooddrive_wayland.c`, `blooddrive_portal.c` | Implemented/partial | See the GNOME blocker below; per-monitor input is unverified |
| `desktop/macos`, `desktop/win32` | `desktop_platform.blood`, `desktop_platform_tests.blood` | Contracts, capability probes, coordinate helpers, and unavailable layers implemented; 17 pure tests pass | Native Windows/macOS backends and hardware tests remain missing |
| `desktop/semantic/` | `desktop_wayland.blood` / native desktop support | Parser and tests reported; live semantic discovery pending | AT-SPI tree and focused-entry acceptance |
| `desktop/preflight/` | `desktop.blood` types only | Missing workflow | Target stability checks before dispatch |
| `surface/` | — | Missing | Surface bindings and gestures |
| `recording/` | `session.blood`, recording helpers | Implemented atomic staged PNG publication, resident CLI/HUD/MCP wiring, bounded stop/finalization retry, protected frames, and microphone PCM sidecar | Shared playback taps, per-segment offsets, AAC streaming, start-time x11grab, export geometry, and sustained GNOME/physical audio remain |
| `telemetry/`, `session_events/` | `telemetry.blood` | Partial | Event projection, retention, pricing, and live stream |
| `shell/`, `subprocess/` | `host.blood`, `main.blood` | Implemented configured shell profiles, production agent_shell supervision, bounded ACP cancellation, and control-latch polling | Managed `desktop='required'` attachment, relay routes, persistent multi-prompt sidecars, and sustained multi-agent acceptance remain |
| `i18n/` | `i18n.blood` | Catalog implemented | Complete translations and localized CLI output |
| `context/` | `control.blood`, `engine.blood` | Partial | Context budgeting and receipts |
| `private_fs/` | `credentials.blood` store | Partial | Private filesystem sandbox |
| `tray/` | `overlay.blood`, `blooddrive_tray.c` | Private SNI/DBusMenu implemented; fork-safe cleanup and 100 repeated private-bus lifecycle runs pass | GNOME host/watcher behavior, visual integration, and target-hardware acceptance remain |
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
- Movement, left/right clicks, and scrolling passed on DP-4, DP-5, and rotated HDMI-3 at their
  expected centers. Drag selection and typing on every scaled/rotated monitor remain pending.
- Portal denial, closure, stale restore tokens, and reconnection need failure-path testing.
- The rebuilt `0233f34` self-check and doctor captured **1920x1080** successfully in three
  consecutive cycles; full-desktop MCP captures were **7680x2920** and changed between calls.
  DP-4, DP-5, and rotated HDMI-3 observations passed with correct labels. The 36-byte mode-`0600`
  restore token was preserved with unchanged SHA-256; GNOME lock state was not toggled.
- DP-4 pointer and AT-SPI editor-buffer acceptance passed at `b659647`; commit `cfeef73` also saved
  exactly `BloodDrive final acceptance 2026-12-30.` and preserved it after reopen. Repeated focus
  changes to Firefox Save As dialogs remain a multi-window limitation.

## Installation and release packaging

Chunk 26 adds only the packaging/documentation surface in this pass:

- `install.sh` provides user-level `install`, `uninstall`, `build`, and `check` actions;
- installation backs up the complete existing config directory before changing files;
- dependency detection covers Blood, a C compiler, `pkg-config`, and the native X11/Xtst/Xext,
  Wayland-client, D-Bus, and libdrm development modules;
- `blooddrive.service` runs `blooddrive daemon run` as a systemd **user** service and includes the
  offline voice environment in `PATH`;
- release commands use `blood build blooddrive.main --release -o blooddrive` after check and test;
- uninstall removes only the installed binary and unit, preserving config, credentials, data,
  models, and backups.

- The release installer installed a checksum-identical binary at `/home/gumbyj/.local/bin/blooddrive`
  and the user service. OpenCode shows `blooddrive` and `rea` connected; direct installed-binary MCP
  capture returned 1920x1080. systemd SIGKILL recovery replaced the daemon PID and stopped cleanly.
  The app-level OpenCode API remains disabled by the session's `MCP Apps` permission.

These files are packaging implementation, not production-readiness evidence. The release gates
below still require current integrated and target-hardware acceptance.

## Quality gates

These are release gates, not claims that the current workspace has passed them:

- [x] `blood check --all-errors` passes on commit `2c3f7c0`.
- [x] Uncached `blood test` passes **493/493**, including pointer-following takeover, config-preservation, profile-directory, MCP stop/resume, confirmation, cross-process authority, daemon reliability, and voice regressions.
- [x] `blood lint` passes with **0 findings** under the documented allowances in `blood-lint.json`.
- [x] The integration lead builds the binary successfully with `--release` on commit `2c3f7c0`.
- [x] CI workflow `dd67909` historically pinned Blood `v0.0.26`; the current workflow uses `v0.0.28`, checks for updates, and covers check, uncached tests, lint, release build, native C syntax, installer/service verification, and diff hygiene.
- [ ] Primary and full-desktop capture performance targets are met consistently: primary median 100.41 ms/p95 146.01 ms; full-desktop median 1665.88 ms/p95 1990.70 ms. A shared-fd persistent GStreamer cache was rejected for protocol/frame safety.
- [x] `blooddrive self-check` and `blooddrive doctor` capture **1920x1080** successfully on the target desktop; three consecutive cycles passed. Brain-provider configuration and the remaining hardware workflows are still open.
- [x] MCP emergency stop regression: **100/100** cycles refused click/text/drag/scroll until local Resume; p50 **0.32 ms**, p95 **0.437 ms**, maximum **2.329 ms**.
- [ ] GNOME portal capture, reconnect, inhibition cleanup, and every monitor region pass hardware tests.
- [ ] Real STT/TTS, spoken interruption, local confirmation, and config preservation pass acceptance.
- [ ] Release packaging, installer/uninstall behavior, and third-party notices are reviewed.

## Current integration handoff

- Current local candidate `f7b76b1` includes parity integration `acf3163`, the AT-SPI timeout fix, and
  orphaned-recording restart finalization.
  It passes **678/678** uncached tests, compiler/lint, release installation, on-demand MCP smoke,
  **100/100** stop and capture-cancellation cycles, **50/50** SIGKILL recovery, and native
  ASan/UBSan/Valgrind gates. The final 120-second mixed soak completed **97/97 cycles with zero
  failures** (peak **3,566,940 KiB RSS**, **39 FDs**, **2 workers**); evidence:
  `/tmp/opencode/blooddrive-mixed-soak-751273.jsonl`. Nothing has been pushed.
- Acceptance item 29 is implemented by `tests/daemon_lifecycle.sh`: a real isolated daemon
  start/status/logs/stop and SIGKILL recovery cycle passes. Item 30 remains intentionally deferred;
  items 31–35 remain hardware-pending.
- `tests/daemon_recovery_stress.sh` passes **50/50** SIGKILL recovery cycles. `tests/stop_stress.py`
  passes **100/100** disposable-X11 stop/resume cycles with **500/500** post-Stop mutations refused.
  Direct-latch idle and four-core-loaded runs pass the **50 ms p95** and **250 ms maximum** goals;
  CLI Resume helper overhead is measured separately.
- The current MCP catalog exposes **21 tools**, including resident Watch lifecycle, semantic AT-SPI
  button actions, and recording start/stop/status/history. Real daemon Watch IPC and native AT-SPI
  discovery/press smoke passed; locked portal capture keeps the live MCP semantic observation smoke
  hardware-pending. The installed process was restarted and OpenCode reports both `blooddrive` and `rea`
  connected while Basalt remains running.
- Tray `b162c2b` fixes forked D-Bus connection and `atexit` ownership. The old implementation fails the
  new child-exit regression; the fixed implementation passes **100** repeated private-bus lifecycle runs
  (100 cycles per run), ASan/UBSan, and Valgrind child tracing. Recording `5bc17bc` passes Xvfb MP4 and
  missing-WAV retry smoke with audio/video streams and no replay. Native HUD `74dbb97` adds
  Automation recording controls and passes real XTest Start/Stop/Status smoke. Capture `7eb2e72`
  passes deterministic spawn/fd/region tests, **20,000** composition comparisons, ASan/UBSan, and
  child-traced Valgrind; live portal latency remains pending while GNOME is locked.
- The eight-hour supervised daemon soak completed **480/480** samples with RSS fixed at **9,612 KiB**
  and FD count fixed at **6**, with no daemon exit or orphan worker. Evidence:
  `/tmp/opencode/blooddrive-soak.3rGWn9/soak-results.jsonl`.
- Guide annotation publishing/replacement/clearing, ACP cancellation, and the pure passive Watch core
  are implemented with focused tests (overlay **38/38**, MCP **36/36**, host **21/21**, Watch **10/10**).
  Resident Watch configuration/worker wiring and target-hardware acceptance remain open.
- The private SNI/DBusMenu tray has real private-bus integration and fork-safe lifecycle tests; the
  native Wayland overlay has pixel/stride/geometry tests and an earlier unlocked GNOME protocol smoke.
  GNOME host/watcher behavior, visual placement, target-monitor capture exclusion, and hardware
  acceptance remain open.
- The current integrated candidate `f7b76b1` is committed locally; nothing has been pushed. It includes
  process-backed HUD discovery, resident task/voice IPC, observation-bound MCP receipts, streaming
  recovery, atomic screenshot publication, portable voice paths, and bounded AT-SPI discovery.
- Control, cancellation, permissions, configuration, voice, daemon, MCP, and OpenCode workstreams
  have integrated changes; the hardware gates below remain open. Lint passes with the documented allowances.
- Commit `6a174fc` fixes ALSA sample-count bounds and raw-pipe capture diagnostics. A fresh physical
  recording transcribed “Hello blood drive” with faster-whisper, and `doctor --test-microphone default`
  captured 1000 ms with nonzero RMS. A live interactive loop completed transcription, Basalt summary
  generation, and the spoken-response path with one completed utterance.
- Commit `2c3f7c0` integrates daemon stalled-client isolation, instance-scoped replay and request
  watermarks, offline voice device routing/reconnect, native HUD states, and the portal stop-delay fix.
  Full uncached tests are **493/493** with **0 lint findings**; physical audio and Wayland capture
  exclusion remain unverified.
- Native HUD acceptance captured Listening, Thinking, Working, Paused, Stopped, confirmation text,
  and Guide annotations on GNOME (`/tmp/opencode/hud-states.png` and related images); 27 overlay and
  18 TUI tests passed. Wayland capture exclusion remains `unknown` and is not claimed verified.
- Real MCP input acceptance at `cfeef73` verified exact pointer centers, left/right clicks, and
  scrolling on DP-4, DP-5, and rotated HDMI-3. Drag selection and per-monitor typing remain open.
- Commit `cfeef73` adds native AT-SPI Ctrl+A replacement and editable focus. The disposable editor
  saved exactly `BloodDrive final acceptance 2026-12-30.` and preserved it after reopen; Firefox
  Save As dialog focus changes remain a repeated multi-window limitation.
- Commits `0f2e5a9`/`0233f34` add kernel-locked cross-process execution authority, fail-closed MCP
  confirmation, and correct observation labels. Live 1920x1080 self-check/doctor and 7680x2920
  full-desktop MCP captures passed; DP-4, DP-5, and rotated HDMI-3 were captured with correct labels.
- Commit `d3c4c61` propagates the shared control latch into MCP primitive execution and waits;
  `open_url` also enforces the exact `xdg-open` shell allowlist.
- The installed `/home/gumbyj/.local/bin/blooddrive` path is verified; OpenCode reports both
  `blooddrive` and `rea` connected. Existing providers, model settings, permissions, REA configuration,
  and other MCP servers were preserved.
- EchoSTT/EchoTTS are test stand-ins, not real speech recognition or synthesis.
- The native X11/XWayland HUD, private SNI/DBusMenu tray, native Wayland overlay, OpenCode
  connection/tool calls, and offline Piper/faster-whisper round trip are named verified results.
  Target-monitor visuals, capture exclusion, and full Guide annotation acceptance remain open.
- Earlier `done`, `live-verified`, and test-count claims in older document revisions were not
  treated as current evidence.
- Licensing and attribution files are present; upstream links and positional-prompt examples are
  documented in `README.md`.
