# BloodDrive chunk tracker

Updated 2026-12-31 by the integration lead. Status levels: 0 missing, 1 designed, 2 implemented, 3 compiles, 4 unit tested, 5 integration tested, 6 hardware verified, 7 production ready. A passing mock test is not hardware verification.

| Chunk | Scope | Status | Dependencies / remaining issues | Verification |
|---|---|---:|---|---|
| 01 | Emergency stop and cancellation | 5 | Physical pointer/keyboard takeover and spoken-stop hardware acceptance remain | 100/100 MCP stop→click→text→drag→scroll cycles refused until local Resume; p50 0.32 ms, p95 0.437 ms, max 2.329 ms |
| 02 | Unified desktop permission engine | 4 | Allow-list schema and daemon target checks need final review | Plan/Guide/app/region/MCP tests pass |
| 03 | Privacy and local confirmation | 6 | Genuine HUD approval and fail-closed timeout verified; remaining console/hardware review stays open | Approved drag completed; unapproved timeout refused; confirmation and privacy regressions pass |
| 04 | Configuration and data preservation | 4 | Live CLI round-trip and migration review remain | 12 config tests pass; BloodDrive profile directories, boundaries/privacy, memory and credentials regressions pass |
| 05 | GNOME Wayland screen capture | 5 | Shared on-demand owner and stop cancellation verified; denial latch, negative-origin gaps, and remaining region/reconnect cases remain | Unlocked three-stream capture and idle cleanup passed; restore token is atomic/private |
| 06 | Multi-monitor and input control | 5 | Mixed-scale logical pointer mapping fixed; repeated Firefox Save As focus changes and other-monitor drags remain | Genuine HUD-approved DP-3 drag ended at X11 `(3072,2724)`, matching the normalized endpoint |
| 07 | Window intelligence and semantic control | 4 | Native AT-SPI tree/focus implemented; OCR, aliases and semantic discovery integration remain | AT-SPI parser/tests pass; live semantic acceptance pending |
| 08 | Action execution and verification | 5 | Action/update/workflow unions, checkpoint/review receipts and post-action capture implemented; full editor-task and owner-driven asynchronous review acceptance remains | 678 project tests pass; workflow and post-action receipt regressions pass |
| 09 | Screenshot and vision optimization | 4 | vision_max_edge is applied in outgoing model requests; production latency/coordinate acceptance remains | Model resize tests pass |
| 10 | Basalt and local model integration | 5 | Basalt routes and Ollama `/api/chat` plus incremental NDJSON streaming/retry/failover implemented; live multi-role/provider acceptance remains | Basalt plan smoke test and 678 project tests pass |
| 11 | Advanced model providers | 4 | Responses, Anthropic, Gemini and realtime codecs implemented; realtime WebSocket transport remains | Adapter tests pass |
| 12 | Real local speech recognition | 6 | Microphone reconnect and mid-task interruption acceptance remain | Physical microphone recording transcribed “Hello blood drive”; live voice loop completed Basalt summary and spoken response; voice/audio 71/71 tests pass |
| 13 | Real local text-to-speech | 5 | Resident Piper/Kokoro/Flite fallback, selected-output routing and 20 ms cancellation implemented; subjective speaker quality and mid-task interruption remain | Live voice loop completed the spoken-response path; voice/audio 71/71 tests pass |
| 14 | Natural conversational voice | 5 | Microphone reconnect, spoken barge-in, and sustained conversation acceptance remain | Live user speech transcribed and Basalt summary/spoken response completed; voice/audio 71/71 tests pass |
| 15 | Production daemon and IPC | 5 | Single portal owner, coalesced leases, stop-file cancellation, and idle cleanup implemented; sustained multi-client sleep/wake acceptance remains | Two concurrent dispatchers shared one daemon; stop interrupted consent and left no owner behind; 685/685 tests pass |
| 16 | Complete MCP feature parity | 5 | 21-tool catalog, action/update/workflow unions, modern discovery/state handles and observation receipts implemented; semantic-query/view-normalized/scoped hold-release/JPEG/budget/owner-review subsets remain | 21 tools discovered; 685/685 project tests and stop/refusal regressions pass |
| 17 | OpenCode and coding-agent integration | 5 | Installed path configured; remaining host presets and app-level MCP Apps permission need review | opencode mcp list shows blooddrive and rea connected; installed-binary screen_capture returned 1920x1080 |
| 18 | Foreground agents and automation | 5 | Configured shell profiles, production agent_shell supervision, bounded ACP cancellation and control-latch polling implemented; managed desktop-required attachment, relay routes and persistent multi-prompt sidecars remain | Host/production-agent regressions and 678 project tests pass |
| 19 | Native floating HUD and tray | 6 | Interactive pill/panel, drag persistence, focus restoration, persistent settings, and Automation recording controls are integrated; GNOME KDE tray host behavior and native wl_surface remain; Wayland capture exclusion unknown | 678 project tests and native event tests pass; tray fork regression fixed; XTest recording Start/Stop/Status passed; final 500x90 pill and 780x960 panel captured; ChatGPT focus preserved through Expand/Close |
| 20 | Guide mode and visual annotations | 4 | Annotation rasterization and Guide rendering implemented; native annotation acceptance remains | Overlay tests pass; draw mocks only |
| 21 | Interactive terminal UI and settings | 6 | Persistent setup, model discovery, and reload verification are hardware-verified; full daemon-backed terminal acceptance remains | Real first-run setup saved onboarding_completed and mistral, then reopened the normal console; 524/524 tests pass |
| 22 | Session events, memory and telemetry | 4 | Structural JSONL events, cursors, metrics and redacted memory implemented; production emission audit remains | Event/telemetry tests pass |
| 23 | Recording, screenshots and surfaces | 5 | Resident CLI/HUD/MCP recording, bounded stop/finalization retry, protected frames and microphone PCM sidecar implemented; shared playback taps, per-segment offsets, AAC streaming, start-time x11grab, export geometry and sustained GNOME/physical audio remain | 678 project tests pass; repeated Xvfb start/stop soak and audio/video retry pass |
| 24 | Performance and resource optimization | 5 | Native zlib PNG encoding, shared AT-SPI snapshots, dynamic response buffers, row copies, and TTL compaction implemented; final <200 ms target and extended stability remain | Informal GNOME checks only; the final benchmark was stopped before all phases completed and is not acceptance evidence; ASan runtime is environment-blocked |
| 25 | Reliability and error recovery | 4 | Portal cleanup/retry, fail-closed capture and agent recovery implemented; sustained failure testing remains | Portal and ACP recovery tests pass; SIGKILL recovery passed |
| 26 | Installation, packaging and documentation | 5 | MIT/Apache notices, voice setup and parity docs added; final notice/release review remains | User install preserved config; checksum-matched binary/service installed; OpenCode connected; SIGKILL recovery and clean stop passed |
| 27 | Cross-platform parity | 3 | Windows/macOS native backends are not integrated; only contracts and honest unavailable layers exist | 17 platform contract tests pass; no Windows/macOS hardware verification |
| 28 | End-to-end acceptance testing | 4 | Scripted harness passes its expected baseline; workflow 29 passes through a real isolated daemon lifecycle, workflow 30 is intentionally deferred, and hardware workflows 31-35 remain pending | 52/52 targeted harness cases and 678/678 full project tests pass; 28 scripted Pass, 1 intentional Fail, 5 Pending-Hardware |

## Active workstreams

- Control/cancellation/permissions: `control.blood`, `engine.blood`, `policy.blood` and their tests.
- Configuration preservation: `config.blood`, `config_tests.blood`.
- Voice/audio: `voice.blood`, `audio.blood` and their tests.
- Daemon/MCP/OpenCode: `daemon.blood`, `mcp_server.blood`, `connect.blood` and their tests.
- Integration lead: portal capture, shared interfaces, builds, commits and documentation.

## Verification log

- `5634284`: shares one AT-SPI observation snapshot with a 100 ms discovery budget,
  reuses dynamic MCP response buffers, compacts expired delivered observations,
  coalesces portal lease operations, and adds a native zlib PNG fast path with
  Sub/Up filtering. Full compiler/uncached tests passed **685/685** with **0**
  lint findings; daemon lifecycle and **50/50** SIGKILL recovery cycles passed.
- `9293711`: saves each mutation before flushing its MCP response, shares one monotonic deadline
  across write/response/close, bounds forced reaping, and extends authenticated IPC waits for busy
  owners. Full compiler/uncached tests passed **683/683** with **0** lint findings.
- `1aea941`: persists MCP state after every served frame and applies one monotonic 120-second
  deadline across resident writes, response waits, and graceful close. The experimental persistent
  GStreamer path was reverted after GNOME showed no latency improvement.
- `207d490`: made resident writes nonblocking with stderr draining, capped each drain, and extended
  graceful close to the full 120-second state-persistence budget. Recovery passed **50/50** SIGKILL
  cycles and stop/resume passed **100/100** cycles with **500/500** mutations refused.
- `341c446`: hardened the resident pipe shim with bounded writes/reaping, graceful state-preserving
  close, stderr draining, capped incremental line framing, SIGPIPE suppression, and colliding-ID
  handling. Capability probes remain side-effect free. Full compiler/uncached tests passed **683/683**
  with **0** lint findings.
- `c3c06cb`: resident MCP children now preserve the exact modern `server/discover` handshake and
  reuse ordered pipe framing across calls; dispatch waits cover portal consent and explicit Stop
  remains latched until Resume. Full compiler/uncached tests passed **683/683** with **0** lint findings.
- `d85ce50`: shared the on-demand daemon as the sole combined portal owner; added leased IPC
  capture/input forwarding, private RGBA handoff, atomic token rotation, denial latching, and
  stop-file cancellation. Full compiler/uncached tests passed **683/683** with **0** lint findings.
  Unlocked GNOME passed sequential/concurrent dispatcher reuse and idle cleanup. A real Basalt task
  completed, and genuine HUD approval completed a mixed-scale drag with the correct DP-3 endpoint.
  Native ASan was refused because `libclang_rt.asan` is missing; no sanitizer pass is claimed.
- `acf3163`: integrated MCP/workflow unions and receipts, client-scoped SHA-256 observations, physical
  evdev takeover, condition-driven Watch, offline voice/configuration hardening, foreground-agent
  supervision, Ollama NDJSON streaming, atomic credentials, and recording stop/finalization retry.
  Full compiler and uncached test gates passed **678/678**, lint passed with **0 findings**, and the
  release/installer/native/ASan/UBSan/Valgrind and on-demand/stress gates passed. The final 120-second
  mixed soak completed **97/97 cycles with zero failures** (peak **3,566,940 KiB RSS**, **39 FDs**,
  **2 workers**); evidence: `/tmp/opencode/blooddrive-mixed-soak-751273.jsonl`.
- `3500f6f`: bounded native AT-SPI initialization and tree walking. Unavailable or slow accessibility
  buses now return an honest unavailable observation instead of a roughly 25-second stall. Live
  semantic targeting, GNOME portal capture, physical audio, and hardware latency remain pending.
- `f7b76b1`: finalizes orphaned active/failed recordings before an explicit restart without replaying
  capture. The final mixed soak passed **97/97 cycles with zero failures**.
- Read-only DeskDive v0.5.2 audit remains a parity estimate, not production readiness. Remaining code
  gaps include managed desktop-required shell attachment/relay routes, persistent multi-prompt
  sidecars, XInput2/32-bit evdev layouts, remote visual decider inference, native HUD `include_hud`
  propagation, true RandR/foreground geometry, and upstream semantic-query/view-normalized/scoped
  hold-release/JPEG/budget/owner-review subsets.
- `b162c2b`: fixed inherited D-Bus connection and `atexit` ownership across forked tray processes. The
  old implementation fails the new child-exit regression. The fixed private-bus suite passed **100**
  repeated initialization/interaction/shutdown runs (100 lifecycle cycles per run), ASan/UBSan, and
  Valgrind child tracing; the test process has zero leaks and no new journal segmentation fault or
  orphan tray process was found. GNOME host/watcher and visual acceptance remain hardware-pending.
- `74dbb97`: added native Automation Record/Stop rec/Status controls with shared Blood/C geometry,
  confirmation gating, keyboard navigation, and real PromptSubmit IPC payloads. Native event tests,
  ASan/UBSan, Valgrind, and real XTest Start/Stop/Status smoke passed; recording captured five frames
  and returned to `Idle`. Emergency Stop remained **100/100** cycles with **500/500** refusals.
- `7eb2e72`: optimized portal GStreamer startup with unified `posix_spawn` actions and direct aligned
  single-monitor composition while preserving independent authorized remotes and fresh-frame/clipping
  behavior. Deterministic spawn/fd/region tests, **20,000** composition comparisons, ASan/UBSan, and
  child-traced Valgrind passed. Full uncached tests **610/610 PASS**, acceptance baseline **52/52 PASS**,
  lint **0 findings**, installer and **50/50** recovery cycles **PASS**. No live latency claim is made
  while GNOME portal capture is locked.
- `5bc17bc`: completed resident recording worker CLI/main/HUD/MCP wiring and explicit audio-mux retry.
  Full uncached tests **610/610 PASS**, lint **0 findings**, release/native/installer checks **PASS**,
  daemon lifecycle and **50/50** SIGKILL recovery cycles **PASS**, acceptance/platform baseline
  **52/52 PASS**. Installed/source SHA-256 is `c9f218361a70d9dd7d3f495f4e52c205c7b20e03c6d863acd28aa80b3842fb60`.
  Xvfb recording produced a valid **0.5 s** MP4; missing-WAV failure preserved video and a second stop
  after supplying the WAV returned `Idle` with audio and video streams. No capture replay occurred.
  GNOME portal capture, physical audio, native `wl_surface`, and remaining hardware gates stay open.
- `42084d3`: integrated the 16-file external Linux audit. Compiler checks, **540/540** uncached
  tests (including both Unix IPC tests), lint, native composition/HUD tests, sanitizers, Valgrind,
  installer smoke tests, release build, and live Wayland self-check/doctor passed. The CI config
  permission test now uses an owned `/tmp` directory with deferred cleanup.
- `34b75d0`: added real resident-daemon acceptance item 29 plus repeatable 50-cycle SIGKILL recovery
  and 100-cycle disposable-X11 emergency-stop stress harnesses. Acceptance item 29 now executes a
  real isolated start/status/logs/stop and crash-recovery cycle.
- Focused integration suites pass: model streaming **46/46**, MCP observation/tools **38/38**, portable
  voice **62/62**, and atomic screenshot publication **5/5**. The full workspace gate is rerun after
  the HUD discovery ownership fix.
- Integrated candidate `a6e26bf`: `blood check --all-errors` **PASS**, uncached tests **601/601 PASS**, lint
  **0 findings**, release build **PASS**, and installer/native checks **PASS**. Source and installed
  SHA-256 match at `a0822437f45a0ff0191df1cb67fbdfd1fc0b2df63dd0250b08e4491cf841504b`; active config
  hash `7b8deaa04c2d34ff77969c55f4eaafce50947f87504e3eb7cabba0ff6fbf6831` is unchanged. Final stress:
  **50/50** recovery cycles and **100/100** stop cycles with **500/500** refusals; direct-latch idle
  and four-core-loaded runs pass **50 ms p95** and **250 ms maximum** goals. Real
  ListeningStart/Stop and OpenCode/REA connections pass. The final locked GNOME self-check/doctor
  failed capture after three attempts; the lock was not toggled.
- Guide annotation publishing, ACP cancellation, and the pure passive Watch core are integrated:
  overlay **38/38**, MCP **36/36**, host **21/21**, and Watch **10/10** focused tests pass. Recovery
  harnesses now wait for zombie PID cleanup after stop; the full suite is **601/601 PASS**.
- Eight-hour supervised daemon soak completed **480/480** one-minute samples with RSS fixed at
  **9,612 KiB** and FD count fixed at **6**, with no daemon exit or orphan worker. Evidence:
  `/tmp/opencode/blooddrive-soak.3rGWn9/soak-results.jsonl`.
- Final MCP integration: **17 tools** including Watch lifecycle and semantic AT-SPI actions. Real
  daemon Watch start/duplicate/status/stop IPC passed without replay. Native AT-SPI smoke discovered
  **239 buttons**, rejected a stale press, and completed a native Settings press. The full suite is
  **601/601 PASS** with **0 lint findings**; locked portal capture remains a hardware blocker.
- Blood 0.0.28 final verification: `blood check --all-errors` **PASS**, uncached tests
  **535/535 PASS**, lint **0 findings**, release build **PASS**, and native event, Xvfb, and
  installer checks **PASS**. The source and installed binary SHA-256 match at
  `845978663a7ab83caed450663ebdfaa016234ef0ad19debb8ac3af33da475243`; the installed self-check
  captured **1920x1080** and doctor confirmed Wayland capture. Jarvis work was stopped and preserved
  in `/tmp/opencode/blooddrive-jarvis-pause`; hardware acceptance and production readiness remain
  pending.
- `56c46f1`: Emergency Stop now exits the HUD and stops the user service cleanly; Xft shutdown no
  longer segfaults. `617e1a7`: persistent ALSA playback removes per-chunk process gaps, and voice
  turns retain conversation history with a longer idle window. Live transcription and multi-turn
  desktop conversation passed; full uncached tests **524/524 PASS**, lint **0 findings**.
- `507077c`: increased the expanded panel to 780x960 and added a smaller bold tab font plus a
  shortened prompt hint. All tab labels and the full prompt instruction are readable in the installed
  panel. Full uncached tests **524/524 PASS**, lint **0 findings**, native event tests and release
  build PASS.
- `519785c`: integrated the interactive native pill/panel, Xft typography, XRandR placement,
  persistent dragging, focus restoration, Basalt discovery/setup, provider role tests, daemon desktop
  operations, and native confirmation. Full uncached tests **524/524 PASS**, lint **0 findings**,
  compiler/native/installer checks and release build PASS. Real panel settings and a Basalt Plan task
  completed with `applied: 0`; OpenCode shows both servers connected. Native `wl_surface`, tray,
  capture exclusion, resident executors, and sustained soak remain open.
- Offline voice acceptance: a live interactive loop transcribed the user’s “Hello blood drive,”
  produced Basalt summary `Hello! How can I help you with a blood drive?`, and completed the
  spoken-response path with one completed utterance and no feedback errors. Physical microphone
  input and the offline Piper/faster-whisper path are verified; reconnect and mid-task interruption
  remain open.
- `6a174fc`: fixed ALSA sample-count bounds and raw-pipe capture diagnostics. A fresh physical
  recording transcribed “Hello blood drive” repeatedly with faster-whisper; doctor captured 1000 ms
  with nonzero RMS. A live Basalt Plan turn was captured; final spoken-response acceptance remains
  in progress. Full uncached tests **493/493 PASS**, lint **0 findings**.
- `2c3f7c0`: integrated daemon stalled-client isolation, instance-scoped replay and request
  watermarks, offline voice device routing/reconnect and Echo rejection, native HUD states, and the
  portal stop-delay fix. Full uncached tests **493/493 PASS**, lint **0 findings**, release build PASS.
  The 100-cycle MCP stop regression passed with p50 **0.32 ms**, p95 **0.437 ms**, max **2.329 ms**.
  Final audio-fixed install matches SHA-256 `f90832fb…`; OpenCode remains connected and service
  start/stop plus earlier SIGKILL recovery passed.
- Native HUD workstream: GNOME captures verified Listening, Thinking, Working, Paused, Stopped,
  model/task/confirmation text, and Guide canvas (`/tmp/opencode/hud-states.png` and related images).
  Overlay 27/27 and TUI 18/18 tests passed; Wayland capture exclusion remains unknown.
- `dd67909`: added pinned Blood v0.0.26 CI workflow for check/test/lint/build/C syntax/packaging.
  Primary Wayland benchmark: median 100.41 ms, p95 146.01 ms, max 206.27 ms. Full-three-monitor
  observation benchmark: median 1665.88 ms, p95 1990.70 ms, max 7215.14 ms; optimization remains open.
  A shared-fd persistent GStreamer cache was rejected for protocol/frame safety.
- `cfeef73` installation: config backup and checksum-matched install succeeded at
  `/home/gumbyj/.local/bin/blooddrive`; OpenCode shows blooddrive and rea connected; installed MCP
  capture returned 1920x1080. systemd start/status/stop and SIGKILL recovery (PID 47212 -> 47239)
  passed, followed by a clean stop.
- `cfeef73` hardware input: real MCP normalized motion reached DP-4 `(6912,1728)`, DP-5
  `(1920,2376)`, and rotated HDMI-3 `(11424,3136)`; left/right click and scroll passed on all three.
  Drag selection and per-monitor typing remain pending.
- `cfeef73`: native AT-SPI Ctrl+A selection/replacement and editable focus added. A disposable editor
  saved exactly `BloodDrive final acceptance 2026-12-30.` and preserved it after reopen. C syntax,
  compiler, **474/474** tests, lint, and release build pass; repeated Firefox Save As focus changes
  remain a multi-window limitation.
- `0f2e5a9`/`0233f34`: kernel-locked execution claims exclude independent CLI/MCP owners; MCP
  sensitive actions fail closed pending local confirmation; observation labels honor requested
  monitors and honest fallback. Compiler, **474/474** uncached tests, lint, release build, and
  packaging checks pass. Three self-check/doctor cycles captured 1920x1080 on the first attempt;
  real MCP full-desktop 7680x2920 frames changed between calls, and DP-4/DP-5/rotated HDMI-3
  observations passed. Acceptance harness remains 52/52 with its documented expected failures and
  five hardware-pending entries.
- `d3c4c61`: MCP primitive execution and waits now consume the shared stop/pause control path;
  flat-tool and `desktop_act` stop/resume regressions pass, and `open_url` enforces its shell
  allowlist. Compiler, **470/470** uncached tests, lint, and release build pass; self-check/doctor
  still report GNOME capture unavailable after three attempts.
- `383ee66`: integrated local commands, profile-specific config/credentials/memory directories,
  structured boundaries/privacy, IPC v2/persistent results, portal lifecycle/region fixes, blocked-action
  enforcement, and MCP stop/resume authority. `blood check --all-errors` PASS; uncached `blood test`
  **469/469 PASS**; `blood lint` **0 findings**; release build PASS. Acceptance/platform harness remains
  **52/52** with two explicit failures and five hardware-pending cases. Rebuilt self-check/doctor still
  report GNOME capture unavailable after three attempts; no live region-capture claim is made.
- `0a69199`: portal/input/takeover/black-frame refusal committed locally; not pushed.
- Restore-token file persistence implemented with user-only mode `0600`; live token file created and rewritten.
- Authorized `OpenPipeWireRemote` fd is retained and passed to `pipewiresrc fd=0`; `target-object=<pipewire-serial>` is parsed from each stream. Portal handle tokens are process/sequence-unique.
- Capture now accepts a desktop origin, crops per-monitor regions, skips non-intersecting streams, and selects the motion stream under the pointer.
- Live `self-check` (before the region refactor): three portal streams consumed 8,294,400 / 21,233,664 / 14,745,600 bytes; `capture: ok`.
- Two real MCP `screen_capture` calls returned 7680x2560 PNGs with non-black content and different frame hashes.
- Historical integrated verification at `77af487`: `blood check --all-errors` passes; uncached `blood test` passes 400/400; release build succeeds.
- Historical integrated verification at `b659647`: `blood check --all-errors` passes; uncached `blood test` passes 450/450; release build succeeds. `blood lint` passes with **0 findings** under the documented allowances in `blood-lint.json`.
- Targeted `acceptance_tests.blood` + `desktop_platform_tests.blood`: **52/52 harness cases pass**. This includes the expected explicit `FAIL` results for workflows 29-30 and five `PENDING-HARDWARE` results for workflows 31-35; it is not a claim that all user workflows passed.
- Native X11/XWayland HUD window was observed during a real Basalt plan and hidden on exit.
- OpenCode 2.7.0 shows both `blooddrive` and `rea` connected; `move_cursor` and `screen_capture` were called through OpenCode.
- Offline voice installation verified with a real Piper synthesis and faster-whisper transcription (`Hello Blood Drive`).
- `blooddrive ui` first-run and normal retained consoles both accepted scripted `q` and exited 0.
- Explicit X11 recording captured one frame and produced a valid MP4 (`ffprobe` duration 0.5 s); raw paths now work across CLI processes.
- Isolated install/uninstall and real systemd user start/status/stop all passed; configuration and voice models were preserved.
- X11 capture benchmark: 20 samples, median 788.4 ms, mean 790.8 ms. Daemon idle measured 0% CPU and 8.8 MiB RSS; SIGKILL restart and graceful stop passed.
- Latest self-check before the input fix: backend `wayland`, `capture_ok:false`, three capture attempts failed, `input_injection:true`, `physical_input_monitoring:false`. The 36-byte portal restore token remained mode `0600`; GNOME was left unlocked at the user's request after acceptance testing.
- Input acceptance at `b659647`: `XWarpPointer` moved the DP-4 pointer to `(5500,899)` for normalized `(0.2704,0.2604)`; AT-SPI `EditableText.InsertText` inserted `BloodDrive X11 acceptance` into the temporary editor buffer. The editor's on-disk save was not verified because the keyboard save shortcut was ignored.
- Current GNOME portal inhibition remains a hardware blocker; region-origin capture and per-monitor input are not claimed live-verified. Fractional XTEST mapping was verified by pointer placement on DP-4, but editor text acceptance remains unverified.
