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

### Current native optimization candidate — `fd412d4`

- `blood check --all-errors`, **715/715** uncached tests, and **0** lint findings passed after the
  final source edits. Native scalar-equivalence, guard-byte, fragmented dispatcher, PNG golden,
  persistent-reader, and cleanup/restart tests passed with GCC ASan/UBSan.
- GNOME `RemoteDesktop.Start` now accepts a valid X11 parent handle and returns a three-stream
  **6432x2560** session. Separate monitor regions and the full canvas produced complete non-black
  RGBA frames; the full canvas was **65,863,680 bytes**. Live native capture passed ASan/UBSan.
- Direct native evidence (`/tmp/opencode/blooddrive_native_wayland_optimization.json`) contains
  **35/35** cached primary-region samples (**0.341 ms p50 / 0.430 ms p95**) and **5/5** full-desktop
  samples (**18.580 ms p50 / 160.467 ms p95**). The live **636,582-byte** primary PNG passed
  independent CRC and inflation checks. These are not updated MCP or raw-X11 measurements.
- The release/installed binary remains the prior `6278f51` build at SHA-256
  `a4901a1e0c123c93401e439f003d23466cf13875ce359de85108ed58dd5f8028`. The lead integration build,
  updated MCP benchmark, physical multi-monitor/mixed-scale/rotation acceptance, and remaining
  reliability reruns are still pending. No production-readiness claim is made.

### Previous integrated candidate — `6278f51`

- `blood check --all-errors`, **715/715** uncached tests and **0** lint findings passed with isolated
  XDG data/config/runtime directories. Native C syntax, 20,000 clipped composition comparisons,
  20,000 native region mappings, fd ownership, one-shot fallback, persistent cache reuse, cleanup,
  and restart tests passed.
- Release and installed SHA-256 both equal
  `a4901a1e0c123c93401e439f003d23466cf13875ce359de85108ed58dd5f8028`.
- Persistent readers cache complete frames per authorized monitor and invalidate them at each
  observation scope. Failed readers stop before one-shot fallback so PipeWire remotes are never
  shared by a reader and a child. Native region copy/resampling has a pure Blood fallback.
- Metadata-only observations skip semantic traversal unless explicitly requested with
  `include_semantics=true`. Topology revisions come from the monitor list already fetched for the
  observation; legacy zero revisions remain valid.
- Historical GNOME authorization blocker at `6278f51`: selection calls completed but `Start` timed
  out, so that commit produced no valid screenshot or full-desktop sample. The `fd412d4` candidate
  above records the parent-handle fix and subsequent native evidence. The sub-10 ms MCP target and
  physical multi-monitor acceptance remain open.

### Previous integrated candidate — `82f446e`

- `blood check --all-errors`, **715/715** uncached tests and **0** lint findings passed. Native C syntax,
  private-bus tray, Python, and diff-hygiene checks passed. Release and installed SHA-256 are both
  `f992574f9ab26dbfedac55fef4c648933655bd8be43d1379bd1266e1c4012773`.
- Isolated mixed soak: **119/119 cycles**, zero failures, baseline RSS/FD/worker counts restored.
  Emergency stop: **100/100 cycles**, **500/500** refused mutations, **0.270 ms p50 / 0.350 ms p95**.
  Capture cancellation: **100/100 cycles**.
- Real FFmpeg rotated recording: two MP4 segments, durations **0.066667 s** and **0.033333 s**, with
  **2 distinct audio hashes**. Cross-process playback tap and token-aware history compaction regressions pass.
- GitHub Actions is monitored on this exact commit; no production-ready or physical-hardware claim is made
  from these isolated tests.

### Capture and dispatch optimization candidate — `5634284`

- Optimizations include a shared AT-SPI observation snapshot with a 100 ms discovery budget, reusable dynamic MCP response buffers, TTL-based delivered-observation compaction, coalesced portal leases, row-copy composition fast paths, and a native zlib PNG encoder with Sub/Up filtering.

- Compiler checks, **685/685** uncached tests, and **0** lint findings passed; release and installed
  binaries match at SHA-256 `fa403439b577ba7dbb6811094b84d3478b7f3258007e85a917c8884a347a5730`.
- The daemon owns one combined portal session across capture, input, recording, Guide mode, monitor
  switching, and MCP calls. Each dispatcher reuses one resident child and forwards modern
  `server/discover` negotiation. Probes are side-effect free; leases, atomic token rotation, denial
  latching, stop-file cancellation, and idle/Emergency Stop cleanup are implemented.
- Unlocked GNOME passed one three-stream capture, sequential and concurrent dispatcher reuse, and
  idle cleanup. OpenCode/Basalt completed a real observation and pointer action. A genuine HUD
  approval completed a drag with the correct mixed-scale DP-3 endpoint `(3072,2724)`; timeout failed
  closed.
- A complete final benchmark has not finished; the partial report is not acceptance evidence.
  Native ASan was refused because the installed compiler-rt package is missing. Physical speaker,
  voice recovery, HUD exclusion,
  recording, and extended stability remain open; no subsystem is marked production ready.

### Earlier integrated candidate — `f7b76b1` (historical)

The current Blood 0.0.28 integrated candidate `f7b76b1` (parity integration `acf3163`, AT-SPI
timeout fix `3500f6f`, restart finalization `f7b76b1`) reports (compiler, test, lint, release, and installation gates passed):

- `blood check --all-errors` passed;
- uncached `blood test` passed **678/678** project tests with **0 skipped**;
- the release build and user installation succeeded; source and installed SHA-256
  `4f058edddb3e237e136802285c6d8e105f3e0464b73ba809d8ae6ff0f4bd4d01` match;
- on-demand MCP smoke, **100/100** emergency-stop cycles with **500/500** refusals, **100/100**
  capture-cancellation cycles, **50/50** SIGKILL daemon recovery cycles, and installer/default-service
  checks passed;
- native HUD, **20,000** portal composition comparisons, private tray, and Wayland overlay tests passed,
  including ASan/UBSan and child-traced Valgrind with zero definite/indirect/possible leaks;
- `blood lint` **passed with 0 findings** under the documented allowances in `blood-lint.json`;
- the installed MCP catalog has **21 tools**, including recording lifecycle/history; OpenCode uses the
  lightweight dispatcher with REA preserved and Basalt remains running with `mistral` and the
  **1,048,576-token** context;
- the final 120-second mixed soak completed **97/97 cycles with zero failures**. Peak samples reached
  **3,566,940 KiB RSS**, **39 FDs**, and **2 workers**; evidence is
  `/tmp/opencode/blooddrive-mixed-soak-751273.jsonl`.

The earlier `7dd0be3` run reported 383/383 tests and a successful build; it remains historical
evidence, not proof for the current workspace. The read-only DeskDive v0.5.2 audit remains a parity
estimate, not production readiness. The current candidate implements substantial MCP/workflow,
physical-input/Watch, offline voice/configuration, foreground-agent, Ollama, and recording subsets.
Remaining gaps include managed desktop-required shell attachment, XInput2/32-bit evdev layouts, remote
visual decider inference, native HUD `include_hud` propagation, true RandR/foreground geometry, and
the upstream semantic-query/view-normalized/scoped hold-release/JPEG/budget/owner-review subsets.
GNOME and physical-audio acceptance remain pending. The packaging pass separately records shell syntax,
installer, and unit-file checks in `HANDOFF.md`.

Additional named integration/hardware evidence from the verification log:

- the historical `a6e26bf` candidate passed **601/601** uncached tests and **0 lint findings**, installed the
  checksum-identical release, and verified real resident ListeningStart/Stop plus OpenCode/REA
  connections. Final stress passed **50/50** recovery and **100/100** stop cycles with **500/500**
  post-Stop refusals. Direct-latch stop measurements passed **0.21–0.24 ms p95** and **48 ms maximum**
  in idle and four-core-loaded runs; the earlier **81 ms** figure included CLI Resume process startup.
- at `56c46f1` / `617e1a7`, Stop exits the HUD and service without a shutdown crash. Persistent
  ALSA playback removes per-chunk gaps, and voice turns retain conversation history with a longer
  idle window. Live speech was transcribed and multiple desktop turns completed before a clean stop.
  Explicit DP-4 targeting fixed Steam profile input; the historical 0.0.26 run had 524/524 tests
  and lint green. The 0.0.28 migration gates are still pending.
- at `519785c`, the native pill/panel provides real expand, microphone, pause/resume, stop, tab,
  prompt, approval, and drag intents. The 500x90 pill and 780x960 panel were captured on GNOME;
  dragging persisted `(100,1400)` on DP-5 across restart. XRandR placement now honors actual X11
  bounds, rotation, fractional scaling, and negative origins. ChatGPT focus `0xc00004` survived
  Expand and Close. First-run setup discovered and saved Basalt `mistral`, and a real panel Plan
  task completed with `applied: 0`. Native `wl_surface`, tray, and Wayland exclusion remain open.
- at `6a174fc`, physical ALSA capture and faster-whisper transcription verified the user’s spoken
  “Hello blood drive” phrase; `doctor --test-microphone default` captured 1000 ms with nonzero RMS.
  ALSA sample-count bounds and raw-pipe diagnostics are fixed. A live interactive loop completed
  transcription, Basalt summary generation, and the spoken-response path with one completed utterance.
- at `2c3f7c0`, daemon stalled-client isolation, instance-scoped replay, request watermarks, offline
  voice device routing/reconnect, and native HUD states are integrated. The 100-cycle MCP stop regression
  passed with p50 **0.32 ms**, p95 **0.437 ms**, and maximum **2.329 ms**; every mutation was refused
  until local Resume. Physical audio and Wayland capture exclusion remain unverified.
- CI workflow `dd67909` historically pinned Blood `v0.0.26`; the current workflow is updated to
  `v0.0.28` and also checks for compiler updates. It covers check, uncached tests, lint, release build,
  native C syntax, installer/service verification, and diff hygiene.
- Primary Wayland capture benchmark (20 samples): median **100.41 ms**, p95 **146.01 ms**, maximum
  **206.27 ms**. Full-three-monitor observation benchmark: median **1665.88 ms**, p95 **1990.70 ms**,
  maximum **7215.14 ms**. Full-desktop optimization remains open; a persistent GStreamer cache was
  rejected because its children shared one PipeWire connection.

- the native X11/XWayland HUD was presented during a real Basalt plan and hidden on exit; native
  Listening/Thinking/Working/Paused/Stopped, confirmation, and Guide states were also captured on
  GNOME (`/tmp/opencode/hud-states.png` and related images); capture exclusion remains unverified;
- OpenCode 2.7.0 listed `blooddrive` and `rea` as connected, and `move_cursor` and
  `screen_capture` were called through OpenCode;
- real Piper synthesis and faster-whisper transcription completed the offline voice round trip
  `Hello Blood Drive`;
- scripted first-run and retained `blooddrive ui` consoles accepted `q` and exited successfully;
- at `383ee66`, local memory/reset commands, BloodDrive-specific profile directories, structured
  boundaries/privacy, IPC v2 persistent results, and MCP stop/resume regressions passed in the full
  suite; portal C/fd/region smoke tests and 37 Wayland tests passed without claiming live capture;
- at `cfeef73`, the release installer preserved configuration and installed a checksum-identical
  binary at `/home/gumbyj/.local/bin/blooddrive`; OpenCode discovery and direct installed-binary MCP
  capture passed. systemd SIGKILL recovery replaced the daemon PID and stopped cleanly.
- at `cfeef73`, real MCP pointer centers and left/right clicks plus scrolling passed independently on
  DP-4, DP-5, and rotated HDMI-3; drag selection remains separately scoped.
- at `cfeef73`, native AT-SPI Ctrl+A replacement and editable focus were implemented. A disposable
  editor saved exactly `BloodDrive final acceptance 2026-12-30.` and preserved it after reopen;
  Firefox Save As dialog focus changes remain a limitation for repeated multi-window acceptance.
- at `0f2e5a9`/`0233f34`, kernel-locked execution claims exclude independent CLI/MCP owners;
  sensitive MCP actions fail closed pending local confirmation, and observation labels follow the
  requested monitor or an honest fallback. Live full-desktop and per-monitor capture evidence is
  recorded above; input, audio, and remaining hardware acceptance are still open.
- at `d3c4c61`, shared stop state reaches MCP primitive execution and waits; flat-tool and
  `desktop_act` refusal/resume regressions pass, and `open_url` enforces the exact shell allowlist;
- at `b659647`, a temporary DP-4 editor received a normalized click at physical pointer `(5500,899)`
  and AT-SPI text insertion of `BloodDrive X11 acceptance`; the on-disk save remains unverified.

- MCP observation/tools tests passed **38/38**, including observation correlation, stale rejection,
  fresh action receipts, and metadata-only behavior. Atomic screenshot publication passed **5/5**;
  portable voice tests passed **62/62**, and model streaming tests passed **46/46**.
- the eight-hour supervised daemon soak completed **480/480** one-minute samples with RSS fixed at
  **9,612 KiB** and FD count fixed at **6**, with no daemon exit or orphan worker. Evidence:
  `/tmp/opencode/blooddrive-soak.3rGWn9/soak-results.jsonl`.
- the historical `a6e26bf` MCP catalog exposed **17 tools**, including resident Watch lifecycle and semantic
  AT-SPI button actions. Real daemon Watch IPC passed without replay. Native AT-SPI smoke discovered **239 buttons**,
  rejected a stale press, and completed a native Settings press; locked GNOME portal capture keeps the
  live MCP semantic observation smoke hardware-pending.
- Guide annotations publish/replace/clear through `Hud.update` with circle/label fidelity and source
  topology (overlay **38/38**, MCP **36/36**). Foreground ACP cancellation sends `session/cancel` and
  drains leader output without descendant pipe waits (host **21/21**). The pure passive Watch core
  passes **10/10** tests for scopes, digests, freshness, budgets, and reset transitions.
- the private KDE SNI/DBusMenu tray passed real private-bus watcher, menu, cleanup, and unavailable-path
  tests. `b162c2b` fixes inherited connection/atexit ownership across forked processes; the old code
  fails the new child-exit regression. The fixed tray passed **100** repeated private-bus lifecycle runs
  (100 cycles per run), ASan/UBSan, and Valgrind child tracing with zero definite/indirect/possible leaks
  and no new journal segmentation fault. Native Wayland overlay pixel/stride/geometry/lifecycle tests and
  an earlier unlocked GNOME create/configure/show/update/coalesce/resize/hide/destroy smoke on DP-2 also
  passed. A later smoke was blocked by GNOME's locked screen, which was not toggled; visual placement,
  GNOME host/watcher behavior, and capture exclusion remain hardware-pending.
- `5bc17bc` wires the resident recording worker through CLI, HUD prompt commands, and the 21-tool MCP
  catalog. Xvfb recording produced a valid **0.5 s** MP4; a missing-WAV mux failure preserved the video,
  and an explicit retry after supplying the WAV returned `Idle` with audio and video streams. No capture
  was replayed. Sustained GNOME recording and physical audio acceptance remain pending.
- `74dbb97` adds native Automation recording controls with real XTest Start/Stop/Status smoke and
  **100/100** emergency-stop cycles (**500/500** refusals). `7eb2e72` unifies portal GStreamer
  `posix_spawn` setup and direct aligned-frame composition while retaining independent remotes and
  fresh-frame/clipping tests. **20,000** composition comparisons, ASan/UBSan, and child-traced
  Valgrind pass; live capture latency remains unmeasured because GNOME is locked.
- the 100-sample capture baseline for binary `02cce43d…` measured primary p50 **886.609 ms**/p95
  **1181.849 ms**, full desktop p50 **1982.288 ms**/p95 **2760.122 ms**, and region p50 **1596.448 ms**/
  p95 **2110.753 ms**, with zero final-run errors. GNOME exposed DP-2/DP-3/transformed HDMI-2, so DP-4
  requests used fallback behavior; the named DP-4/DP-5/HDMI-3 acceptance remains pending.

The earlier self-check before the input fix returned `capture_ok:false` after three attempts;
the 36-byte mode-`0600` portal token was preserved. GNOME was left unlocked at the user's request
after that historical acceptance run. The current locked run is denied with portal `response 2`;
GNOME portal inhibition, current region-origin capture, and per-monitor input remain pending. No
production-ready claim is made from the tests or smoke tests above.

## Desktop and platform backends

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| X11 capture, XTEST input, RandR/EWMH identity | `desktop_x11.blood`, `blooddrive_x11.c` | Implemented and unit tested: RandR output names/origins/scale, actual window ID/app/PID/lifetime/bounds, topology revision; native Xvfb and ASan/UBSan harness passed | Physical multi-monitor and native Wayland-window acceptance remain |
| Fake desktop backend | `desktop_fake.blood` | Implemented; historical unit and Fake-backend integration coverage | Keep pointer-following and takeover regressions in the current suite |
| GNOME ScreenCast portal capture | `desktop_wayland.blood`, `blooddrive_portal.c` | Implemented; `fd412d4` GNOME Start accepted with an X11 parent handle, and direct native three-monitor/full-canvas RGBA captures passed | Updated release/MCP benchmark, denial/cancellation, negative-origin gaps, and remaining region/reconnect cases need verification |
| Region-origin capture and cropping | `desktop_wayland.blood`, `blooddrive_portal.c` | Implemented; full-desktop and DP-4/DP-5/rotated HDMI-3 MCP captures passed with correct labels | Verify negative origins, gaps, and every remaining region/scale case |
| Portal RemoteDesktop input | `desktop_wayland.blood`, `blooddrive_portal.c`, `blooddrive_wayland.c` | DP-4 `(6912,1728)`, DP-5 `(1920,2376)`, rotated HDMI-3 `(11424,3136)` centers verified; left/right click and scroll passed on all three; AT-SPI editor save/reopen passed | Drag selection and repeated native-focus acceptance remain |
| GNOME session inhibition recovery | `blooddrive_portal.c` | Implemented process-exit `Close` cleanup | GNOME inhibits new RemoteDesktop sessions while earlier sessions remain live; repeated-session and restart behavior is unverified |
| KWin ScreenShot2 capture | `desktop_wayland.blood` | Implemented seam/fallback; portal path is used on GNOME | KWin-specific live capture remains unverified |
| Wayland monitor enumeration | `desktop_wayland.blood` | Implemented; enumeration was reported live | Multi-monitor acceptance remains pending |
| AT-SPI semantic tree | `desktop_wayland.blood`, native AT-SPI shim | Parser/focus tests plus native Ctrl+A replacement, editable focus, exact editor save, and reopen persistence passed | Repeated multi-window focus and broader semantic discovery remain |
| Windows and macOS contracts | `desktop_platform.blood`, `desktop_platform_tests.blood` | Implemented contracts, coordinate helpers, capability probes, and honest unavailable layers; 17 pure tests pass | Native Windows Graphics Capture/Win32/UI Automation and ScreenCaptureKit/Quartz/Accessibility backends remain unimplemented; no hardware verification |
| Window geometry, passive observation, preflight | `desktop.blood` types only | Partial type scaffolding; workflows missing | Target checks, hit-testing, and passive observation |
| Capture exclusion and intervention capabilities | `desktop.blood`, `overlay.blood` | Partial flags/domain model | Native backend enforcement and visible intervention UI |

## Control, policy, and execution

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| Run/plan/guide task kinds | `control.blood` | Implemented; historical regression and Basalt plan smoke tests | Current end-to-end acceptance |
| Capture → brain → act loop | `control.blood` | Implemented; historical model smoke tests | Multi-step real-desktop task |
| Plan/Guide never inject input | `control.blood` | Implemented with regression coverage reported | Re-run against current integration |
| Ownership, claims, holds, permissions, confirmation gates | `engine.blood`, `control.blood`, `mcp_server.blood` | Implemented/partial; MCP stop latch and blocked-action dispatch regressions pass | Route every MCP/daemon mutation through the shared engine; genuine local approval and cross-process claims remain |
| Blocked/private apps and regions | `policy.blood` | Implemented; structured boundaries/privacy and fail-closed policy tests pass | Live region enforcement and native identity acceptance remain |
| Pointer/user takeover | `control.blood`, `engine.blood`, `mcp_server.blood`, `desktop_x11.blood` | Implemented evdev button/scroll/motion/key takeover, 350 ms double-Escape, pause/resume, and deterministic tests | XInput2/32-bit layouts and live GNOME takeover remain |
| Semantic actions and receipts | `mcp_server.blood`, `control.blood` | Action/update/workflow unions, checkpoint/review receipts, client scopes, SHA-256 observations, semantic-only no-raster observations, JPEG input/output, and topology invalidation implemented and unit tested | Semantic query/node targets, view-normalized coordinates, scoped hold/release, observation budgets, and owner-driven asynchronous review remain |
| Local `/remember` and `/reset_session` commands | `control.blood`, `credentials.blood` | Implemented; one-shot persistence and reset regressions pass | Trusted-origin gating when remote prompts are connected |
| Full session lifecycle and reset taxonomy | `control.blood` | Partial state machine | Align lifecycle, pause causes, and full reset semantics with upstream |

## Models, voice, and local AI

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| Provider resolution and five routing roles | `models.blood`, `config.blood` | Implemented; historical unit tests | Decide/motor/verify use in the actual loop and failover |
| OpenAI-compatible, DeepSeek, Ollama, Gemini kinds | `models.blood` | Implemented; native Ollama `/api/chat` and incremental NDJSON tests pass | Live provider acceptance beyond Basalt and Ollama tool/thinking exposure remain |
| Basalt loopback chat, SSE, vision, discovery | `models.blood` | Implemented; deterministic streaming retry/failover and historical hardware smoke tests reported | Live provider acceptance and incremental-stream retry remain |
| Vision resizing | `models.blood` | Implemented image/PNG helpers and outgoing-request application | Production latency and coordinate acceptance |
| Resident local STT/TTS, playback tap, and cancellation | `voice.blood`, `audio.blood`, `session.blood`, `daemon.blood` | Implemented offline wake enforcement, streaming STT/TTS, bounded engine cancellation, multi-worker cleanup, persistent playback reopen, and generation-scoped cross-process playback tap mixed into recording WAV | Physical microphone/speaker reconnect, AudioServer restart, sentence-level synthesis, and mid-task interruption acceptance remain |
| Echo STT/TTS | `voice.blood` | Test stand-in only | Must not be presented as speech recognition or synthesis |
| VAD, wake words, push-to-talk, emergency phrases | `voice.blood` | Implemented; historical synthetic/unit coverage | Real spoken barge-in and mid-task stop |
| Realtime and additional provider adapters | — | Missing | Responses, Anthropic, decisions, Gemini Live, OpenAI Realtime, Qwen Omni |
| Pricing and cost accounting | `telemetry.blood` | Placeholder/partial ledger | Real provider tariffs and pricing |

## MCP, daemon, hosts, and automation

| Feature | Blood home | Current status and evidence | Remaining gap |
|---|---|---|---|
| Stdio MCP server and desktop tools | `mcp_server.blood` | Implemented; 21-tool catalog, action/update/workflow unions, modern discovery/metadata/state handles, and observation receipts | Full response-envelope, semantic-query, scoped hold/release, JPEG/budget, and owner-review parity remain |
| Host registration | `connect.blood` | Implemented; OpenCode now shows `blooddrive` and `rea` connected using `/home/gumbyj/.local/bin/blooddrive`; installed MCP capture passed | App-level MCP Apps permission remains disabled; remaining host presets/backup rollback need verification |
| Resident daemon start/stop/status/logs | `daemon.blood`, `main.blood` | Implemented; real acceptance item 29 start/status/logs/stop, SIGKILL recovery, and **480/480** eight-hour soak samples pass | Multi-client sleep/wake and runtime-lock acceptance remain |
| Unix-socket IPC and multi-client behavior | `daemon.blood`, `host.blood` | IPC v2, stalled-client isolation, instance-scoped replay, request watermarks, and invalid-scope regressions pass | Sustained multi-client soak, sleep/wake reconnect, and runtime-lock acceptance remain |
| Foreground agent shell and subprocess supervision | `host.blood`, `main.blood` | Implemented configured profiles, managed `desktop='required'` attach-only binding, invocation identity, trusted single-use local approval, persistent bounded multi-prompt sidecars, and bounded ACP cancellation | Relay routes, remaining named presets, and sustained multi-agent acceptance remain |
| Session events and persistent memory | `telemetry.blood`, `credentials.blood` | Partial scaffolding | Event projection, retention, pricing, and live event streaming |

## UI, i18n, packaging, and remaining subsystems

| Feature | Blood home | Current status | Remaining gap |
|---|---|---|---|
| HUD domain and layout | `overlay.blood`, `blooddrive_hud.c`, `tui.blood` | Interactive pill/panel, drag persistence, Xft text, real model/task/settings, focus restoration, private SNI/DBusMenu tray with recording Start/Stop intents, and native Wayland overlay are integrated | Target-monitor visuals and Wayland capture exclusion remain unverified |
| Guide annotations and visible HUD states | `overlay.blood` | Domain and native second-canvas rendering implemented; MCP publishing and shape fidelity are incomplete | Publish/clear through `Hud.update`, complete circle/label fidelity, and verify capture exclusion on target hardware |
| Interactive TUI console | `tui.blood` | Persistent first-run discovery/setup and reload verified on the real profile; 524/524 tests pass | Full daemon-backed terminal loop and remaining settings acceptance |
| i18n catalog | `i18n.blood` | Implemented catalog; historical unit tests | Complete translations and localized CLI output |
| Recording, screenshot export, external surfaces | `session.blood`, recording helpers | Implemented 30 fps raw-frame recording, per-segment audio seek/trim, cross-process playback tap, pinned mixed WAV retry, atomic PNG/MP4 publication, and protected frames; real FFmpeg rotation passed with distinct segment audio | AAC streaming, start-time x11grab, export/window geometry, and sustained GNOME/physical-audio acceptance remain |
| Windows and macOS backends | `desktop_platform.blood` | Contracts and unavailable layers implemented; native backends missing | Native backend implementations and hardware tests |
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

The GNOME Start parent-handle fix is verified natively at `fd412d4`, but the updated release/MCP
benchmark, portal inhibition/reconnect cases, region refactor, and physical-hardware acceptance
still prevent a general production-ready claim.
