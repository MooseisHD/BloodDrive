# BloodDrive handoff: current state and next work

Current integration handoff: 2027-01-01, based on pushed commit
`01e3b78348fbbb9d6cf68ee284f9cdbec6bf1f32`; see [TUTORIAL.md](TUTORIAL.md) for the quickstart and
[README.md](README.md) for build/release commands. The working tree also contains the confirmation
freshness regression fix and the portal reliability edits described below. The release build and
user installation must be refreshed before those uncommitted source changes can be released.

## Confirmation safety and portal reliability working tree — 2027-01-01

- `blood check --all-errors`, **718/718** uncached tests, and `blood lint` (**0 findings**) pass.
- Destructive MCP actions now sample a fresh monotonic timestamp after approval before checking
  observation freshness. A regression advances the clock inside `confirm()`, expires a one-
  nanosecond-TTL observation, and verifies that no input is injected. Existing application/window
  change and unknown-focus approval regressions also pass.
- Full-canvas portal composition now fails when an overlapping monitor lies outside the authorized
  canvas, when a per-monitor frame is empty, or when any requested region is missing instead of
  returning a partial screenshot. The updated frame-acquisition and malformed-handshake branches
  preserve the authorized session for a later explicit retry.
- The existing release and installed binaries still match SHA-256
  `2bf615237bbb4e00542a80090e6ffbc32f1895d5b960d900be5f5703f7e7a370`, but they predate these
  working-tree edits. No integration build or reinstall was performed for this handoff.
  `blooddrive.service` remains **disabled and inactive**.

## Native optimization and GNOME Start milestone — `fd412d4` (historical)

- The final source gates passed `blood check --all-errors`, **715/715** uncached tests, and **0**
  lint findings with isolated XDG directories, `BLOOD_JOBS=2`, `nice -n 10`, and `ionice -c3`.
  Native composition, guard-byte, fragmented-dispatch, persistent-reader, and restart tests passed
  in normal and GCC ASan/UBSan builds. Opaque RGB and translucent RGBA PNGs match independent
  scalar/zlib golden encodings byte-for-byte.
- Dispatcher response reads now go directly into the native pending allocation, consumed lines use
  an offset instead of a per-line `memmove`, response buffers grow in place, and redundant response
  string clones are removed. PNG deflation writes directly at `dst + 41`, removing the overlapping
  IDAT `memmove`. Temporary timing logs were removed.
- GNOME `RemoteDesktop.Start` no longer times out in the explicit live harness. The portal now
  supplies a valid X11 root parent handle (`x11:<XID>`) when XWayland is available, with the
  empty-string fallback preserved. `Start` returned a three-stream **6432x2560** canvas; separate
  primary, secondary, and rotated-monitor region captures all returned complete non-black RGBA
  frames. The full canvas returned **65,863,680 bytes**, and the live capture passed ASan/UBSan.
- Direct native Wayland evidence is saved in
  `/tmp/opencode/blooddrive_native_wayland_optimization.json`: **35/35** cached primary-region
  samples at **0.341 ms p50 / 0.430 ms p95**, and **5/5** full-desktop samples at **18.580 ms p50 /
  160.467 ms p95 / 160.467 ms max**. These are native persistent-reader measurements, not MCP
  screenshot latency or raw X11 capture measurements. The live primary PNG was **636,582 bytes**
  and passed independent chunk-CRC and zlib-inflation validation.
- The release and installed binaries still have the prior SHA-256
  `a4901a1e0c123c93401e439f003d23466cf13875ce359de85108ed58dd5f8028`; they do **not** include
  `fd412d4`. The lead integration build and updated MCP benchmark remain required before claiming
  the primary-MCP, full-MCP, or release gates. No autostart or service-enablement change was made,
  and all temporary capture harnesses closed their portal sessions.

## Persistent capture and observation milestone — `6278f51`

- `blood check --all-errors`, **715/715** uncached tests and **0** lint findings passed with isolated
  XDG data/config/runtime directories. Native composition, clipped-region equivalence, fd ownership,
  one-shot fallback, persistent cache reuse, cleanup and restart tests passed.
- Release and installed binaries match at SHA-256
  `a4901a1e0c123c93401e439f003d23466cf13875ce359de85108ed58dd5f8028`.
- Persistent per-monitor GStreamer readers now cache complete RGBA frames, use observation-scoped
  sequence invalidation, stop during portal/idle cleanup, and fall back to one-shot children without
  sharing a failed reader's PipeWire remote. Native region resampling preserves the Blood fallback's
  clipping and nearest-neighbour geometry.
- Metadata-only observations skip semantic traversal unless `include_semantics=true`; topology
  revisions are derived from the monitor list already fetched for an observation. Legacy ledger
  entries with revision zero remain valid, while real revisions still invalidate stale actions.
- The final isolated benchmark did **not** produce valid screenshot samples: GNOME accepted
  `CreateSession`, `SelectDevices`, and `SelectSources`, but `RemoteDesktop.Start` timed out after
  60 seconds. Input then reported no live portal session. The sub-10 ms screenshot/full-desktop goal
  remains unverified; no latency acceptance is claimed from this run. The temporary daemon was
  stopped and `blooddrive.service` remains disabled/inactive.
- GitHub Actions run `53031761847` was queued for this exact commit at handoff. Continue monitoring
  it on the final commit; physical three-monitor, mixed-scale, rotated-monitor, hotplug, voice and
  native HUD acceptance remain open.

## Verified playback and context milestone — `82f446e`

- `blood check --all-errors`, **715/715** uncached tests and **0** lint findings passed. The release and
  installed binaries match at SHA-256 `f992574f9ab26dbfedac55fef4c648933655bd8be43d1379bd1266e1c4012773`.
- The isolated mixed soak completed **119/119 cycles with zero failures** and returned to zero RSS, FDs and
  workers. Emergency stop passed **100/100 cycles with 500/500 mutations refused**, measuring
  **0.270 ms p50 / 0.350 ms p95** (maximum 23.784 ms). Capture cancellation passed **100/100 cycles**.
- Cross-process playback tap is bounded, generation-scoped and mixed into the pinned 48 kHz WAV. Real FFmpeg
  rotation produced two MP4 segments with distinct audio hashes and durations `0.066667` and `0.033333` seconds.
  The CLI recording-worker spawn now uses the resident daemon PID, not the exiting CLI PID.
- Token-aware history compaction folds older exchanges only after the legacy history bound is exceeded;
  capability discovery is lazy and does not add requests to single-turn or stopped-before-inference sessions.
- Managed agent attachment/identity, semantic-only observations, JPEG support, RandR topology invalidation,
  tray recording controls, and offline voice/audio recovery remain integrated from `158eb7f`.
- `blooddrive.service` remains disabled/inactive and no autostart entry was added. OpenCode's lightweight
  `mcp-dispatch`/`pool=false`, REA, and Basalt `mistral` with the **1,048,576-token** context are preserved.
  Physical multi-monitor, microphone/speaker recovery and HUD-exclusion acceptance remain hardware gates.

## Previous integrated milestone — `158eb7f` (historical)

The `158eb7f` candidate passed **710/710** tests, the **120/120** soak and **0.364 ms** stop p95. Its release
hash was `bdc82e7fe2e928af96ae9aca159b5de50073274b03d77ed11afcfed3e5644fad`.

## Capture and dispatch optimization milestone — `5634284`

- Optimizations include a shared AT-SPI observation snapshot with a 100 ms discovery budget, reusable dynamic MCP response buffers, TTL-based delivered-observation compaction, coalesced portal leases, row-copy composition fast paths, and a native zlib PNG encoder with Sub/Up filtering.

- The on-demand daemon is now the single owner of the combined RemoteDesktop/ScreenCast
  session. Each dispatcher reuses one resident full MCP child and forwards the exact
  `server/discover` handshake; actual capture and input go through authenticated daemon IPC;
  capability, discovery, status, and diagnostics probes do not create a session or display consent.
  Lease files keep the owner alive during active calls, and idle/Emergency Stop closes the session
  while retaining the restore token for the next explicit request.
- Restore-token replacement is atomic and private (`0600`), stale tokens are cleared before the
  no-token retry, and denial/cancellation is latched until an explicit owner close/retry. A stop
  file interrupts a blocked portal wait so daemon shutdown remains responsive.
- Unlocked GNOME verification passed one combined three-stream capture, three sequential MCP calls
  through one dispatcher, two concurrent dispatchers with one daemon, and idle shutdown. A real
  OpenCode/Basalt task completed `desktop_observe` and `move_cursor`; the observation label now
  falls back to the actual primary monitor instead of a stale configured ID.
- Genuine HUD approval completed a destructive drag. The final DP-3 pointer was `(3072,2724)` in
  X11 root coordinates, matching the normalized endpoint after mixed-scale conversion. A timeout
  without approval failed closed.
- `blood check --all-errors`, **685/685** uncached tests, and `blood lint` (**0 findings**) passed.
  The release binary and installed binary have matching SHA-256
  `fa403439b577ba7dbb6811094b84d3478b7f3258007e85a917c8884a347a5730`.
  `blooddrive.service` remains disabled/inactive; OpenCode's `mcp-dispatch`/`pool=false` registration,
  REA, and Basalt `mistral` with the **1,048,576-token** context are preserved.
- A complete final benchmark has not finished. The saved report is partial because the run was
  stopped to avoid desktop lag; informal latency checks are not acceptance evidence. Native ASan could not run because the
  installed Clang lacks `libclang_rt.asan`; this is an environment refusal, not a passing sanitizer
  claim. Physical speaker, voice interruption/recovery, native HUD exclusion, recording, and the
  remaining extended-stability gates are still open. BloodDrive is not yet production ready.

## Earlier integrated candidate — `f7b76b1` (historical)

- Local milestones `acf3163` (Linux parity and recording lifecycle), `3500f6f` (bounded AT-SPI
  discovery), and `f7b76b1` (orphaned-recording restart finalization) are committed locally. `origin/main` is `d294db65ce93532b0aa1dca58bff0bc313242381`;
  the branch is ahead seven commits and nothing has been pushed.
- The candidate passed `blood check --all-errors`, **678/678** uncached tests with **0 skipped**, and
  `blood lint` with **0 findings**. Release build and user installation succeeded; source and installed
  SHA-256 match at `4f058edddb3e237e136802285c6d8e105f3e0464b73ba809d8ae6ff0f4bd4d01`.
- On-demand MCP smoke passed catalog-only startup, real calls, Watch idle cleanup, Stop non-respawn,
  and concurrent dispatch. Emergency Stop passed **100/100** cycles with **500/500** post-Stop
  refusals; capture cancellation passed **100/100** cycles. Daemon recovery passed **50/50** SIGKILL
  cycles, and the isolated installer/default-service tests passed.
- Native HUD, **20,000** portal composition comparisons, private tray, and Wayland overlay tests passed,
  including ASan/UBSan and child-traced Valgrind with zero definite/indirect/possible leaks. Repeated
  native tray and portal runs also passed **100/100** iterations.
- The installed MCP catalog has **21 tools**. OpenCode uses the lightweight `mcp-dispatch` registration
  with REA preserved; Basalt remains running with `mistral` and the **1,048,576-token** context.
  `blooddrive.service` remains **disabled and inactive**.
- The final 120-second mixed soak completed **97/97 cycles with zero failures**. Peak samples reached
  **3,566,940 KiB RSS**, **39 FDs**, and **2 workers**; evidence is
  `/tmp/opencode/blooddrive-mixed-soak-751273.jsonl`.
- **BloodDrive is not production ready.** GNOME remains locked and portal `CreateSession` is denied
  (`response 2`), so live capture latency, target-monitor placement/capture exclusion, physical audio,
  multi-monitor input, native confirmations, and suspended/resumed hardware acceptance remain open.
  GNOME’s lock state was not toggled.

## Earlier on-demand startup and crash stabilization — 2026-12-31

- `blooddrive.service` is **disabled and inactive**. Installation now disables and stops the unit by
  default; only explicit `install --enable-service` enables and starts it. The unit has `Restart=no`,
  so crash recovery cannot resurrect an intentionally stopped session. Fresh-install and reinstall
  regression coverage is in `tests/install_on_demand.sh`.
- OpenCode **2.7.0** was starting the full `blooddrive mcp` process for catalog discovery with
  `pool=true`. The new `mcp-dispatch` mode keeps only the catalog/framing transport alive and launches
  one full server per actual `tools/call`, serialized by a cross-dispatcher lock. The live OpenCode
  registration now uses `mcp-dispatch` and `pool=false`; REA, Basalt, model routing, and the
  **1,048,576-token** context are unchanged. `tests/on_demand_smoke.py` verifies catalog-only startup,
  real calls, Watch idle cleanup, Stop non-respawn, and concurrent dispatch.
- On-demand daemon startup is marked separately from manual foreground/resident operation. Read-only
  and stop requests probe without starting a daemon; Watch/recording start requests start it on demand.
  Idle cleanup releases inputs, closes capture, cancels audio, hides the HUD, stops task/voice/Watch/
  recording workers, and exits after the configured short timeout. Manual sessions and deliberate
  Watch/recording/voice work remain active.
- **Tray crash:** inherited child `atexit` cleanup released the parent's SNI name; the test client then
  received an empty watcher list and hit libdbus's empty/off-end iterator path. `b162c2b` adds fork-child
  reset and owner-PID guards. Explicit empty watcher/`EventGroup`/`AboutToShowGroup` regressions were
  added. **100** lifecycle runs and **20** child-traced Valgrind iterations pass with no new journal
  segmentation fault.
- **Portal Valgrind failures:** the fixture symlinked `gst-launch-1.0` to `/proc/self/exe`, which is
  Valgrind's launcher under child tracing, and the closed-fd case closed Valgrind's own stderr. The
  fixture now resolves the real test binary and preserves only Valgrind's log descriptor. Normal and
  ASan/UBSan runs close all three standard descriptors. **100** spawn regression runs and **20**
  child-traced Valgrind iterations pass; no portal application memory defect was established.
- **X11 observation crash:** `desktop_observe` could query a title for X11 `PointerRoot` (`focus == 1`),
  causing `BadWindow` in `X_GetProperty` and terminating MCP. `ff0802f` rejects `None` and
  `PointerRoot` before the property read and adds a focus-sentinel regression. **100/100** capture
  cancellation cycles and **500/500** post-Stop mutation refusals pass.
- GNOME remains locked; no lock-state change was made. A fresh installed-binary benchmark at `ba8211a`
  (SHA-256 `570da70390893296e79625054fd0eb1c2f9babf4bfa10f0a431e6eb19d29515d`) reported
  `CreateSession denied (response 2)` in primary, full-desktop, and region modes: **22 errors per mode,
  zero valid samples**. Evidence: `/tmp/opencode/blooddrive_capture_locked_current.json`. Native
  Wayland presentation, target-monitor visuals, physical audio, portal reconnect, and live latency
  acceptance remain hardware-pending.

## Linux parity integration and remaining gaps — 2026-12-31

- `acf3163` integrates the MCP action/update/workflow unions, modern discovery/metadata/state handles,
  client-scoped observation correlation, SHA-256 frame receipts, workflow checkpoint/review receipts,
  physical evdev takeover, condition-driven Watch, offline voice/configuration hardening, foreground
  agent supervision, Ollama NDJSON streaming, and recording lifecycle/audio finalization. These are
  source and deterministic-test results, not a claim of full DeskDive parity or hardware acceptance.
- `3500f6f` bounds native AT-SPI initialization and tree walking. An unavailable or slow accessibility
  bus now produces an honest unavailable observation instead of a roughly 25-second stall; live semantic
  targeting still requires target-desktop verification.
- Remaining code gaps include managed `desktop='required'` shell attachment and relay routes, persistent
  multi-prompt conversation sidecars, XInput2/32-bit evdev layouts, remote visual decider inference,
  native HUD service propagation for `include_hud`, true X11 RandR output names and foreground-window
  bounds, and the upstream semantic-query/view-normalized/scoped hold-release/JPEG/budget/owner-review
  subsets.
- GNOME portal authorization/reconnect, target-monitor placement and capture exclusion, physical audio,
  multi-monitor input, native confirmation workflows, and live performance targets still require an
  unlocked desktop. No lock-state change or production-readiness claim is made.

## Blood 0.0.28 migration — previous release verified

- The optional Jarvis port was stopped for this review. Its untracked files were preserved in
  `/tmp/opencode/blooddrive-jarvis-pause` and are not part of the BloodDrive changes.

- `package.blood` now pins Blood **0.0.28**, and `package.lock` has been regenerated for the
  0.0.28 dependency tag. CI installs 0.0.28 and checks for compiler updates.
- A daily OpenCode automation (`aut_2c8ffcc64001JwkPNnFk6YMuBz`, 09:00 UTC) checks for newer
  Blood releases, migrates and validates them locally, and never pushes automatically.
- The 0.0.28 manifest migration adds the required grant sources and a direct TLS dependency.
  The root HTTP provider now provides `tls.Unaudited`; a live HTTPS handshake/request still
  needs verification before claiming HTTPS compatibility.
- Previous 0.0.28 release verification passed: `blood check --all-errors`, **535/535** uncached tests, and
  `blood lint` with **0 findings**. The release build and user installation also passed. Native
  C/event, Xvfb, and installer checks pass. The source and installed binary have matching SHA-256
  `845978663a7ab83caed450663ebdfaa016234ef0ad19debb8ac3af33da475243`; the installed self-check
  captured **1920x1080**, and doctor confirmed Wayland capture. Hardware-specific acceptance and
  production-readiness claims remain pending. The **524/524** result below is retained as the last
  fully verified 0.0.26 integrated run.

## External audit and reliability evidence — 2026-12-31

- Audit patch `b37fa3a6…` applied to all 16 files at base `f6c8754` and was committed locally as
  `42084d3`. That revision passed compiler checks, **540/540** uncached tests (including both Unix
  IPC tests), lint, native composition/event tests, ASan/UBSan, Valgrind, installer smoke tests,
  release build, and live Wayland self-check/doctor. The CI config-permission test now uses an owned
  `/tmp` directory with deferred cleanup.
- The integrated candidate then passed **550/550** uncached tests and **0 lint findings** after the
  daemon acceptance harness was fixed to prefer the repository binary. Further HUD, screenshot,
  streaming, and MCP edits are being validated separately before the final release claim.
- The reusable capture benchmark is `/tmp/opencode/blooddrive_capture_benchmark.py`. Its 100-sample
  baseline for binary `02cce43d…` reported primary p50 **886.609 ms**, p95 **1181.849 ms**, max
  **2335.908 ms**; three-monitor full desktop p50 **1982.288 ms**, p95 **2760.122 ms**, max
  **3109.588 ms**; selected region p50 **1596.448 ms**, p95 **2110.753 ms**, max **2892.650 ms**.
  All 300 final frames were non-empty/non-black with zero final-run errors. GNOME exposed DP-2, DP-3,
  and transformed HDMI-2 during this run, so DP-4 requests exercised fallback behavior; this is not
  acceptance evidence for the named DP-4/DP-5/HDMI-3 arrangement.
- `tests/daemon_recovery_stress.sh` passed **50/50** SIGKILL recovery cycles with no stale marker or
  surviving worker. `tests/stop_stress.py` passed **100/100** disposable-X11 stop/resume cycles and
  refused **500/500** post-Stop mutations. CLI Resume helper measurements were approximately
  **31 ms p50 / 49 ms p95** idle and **49 ms p50 / 81 ms p95 / 154 ms max** under deliberate CPU load;
  the later direct-latch benchmark isolates Stop from that helper overhead and meets the target.
- Focused integrated suites pass: model streaming **46/46**, MCP observation/tools **38/38**, portable
  voice **62/62**, and atomic screenshot publication **5/5**. The full workspace gate is rerun after
  the remaining HUD discovery ownership fix.
- Streaming provider recovery now retries transport/status/body-read failures only before the first
  delta, with ordered failover and deterministic partial-delivery guards. Voice model and virtualenv
  paths resolve from `BLOODDRIVE_DATA`, XDG data home, or HOME; watcher processes receive the resolved
  directory explicitly. Physical audio and live provider acceptance remain hardware-pending.
- Screenshot export now stages mode-0600 siblings, reads back and validates the PNG, commits durably,
  preserves replacement behavior, cleans temporary files on errors/cancellation, and checks directory
  identity. Five focused publication tests and lint pass; resident recording/audio-mux acceptance is
  still separate.
- The private SNI/DBusMenu tray tests pass with a real private bus, watcher, menu, cleanup, and
  unavailable paths. The native Wayland overlay tests pass pixel/stride/geometry/lifecycle checks;
  an earlier unlocked GNOME smoke passed create/configure/show/update/coalesce/resize/hide/destroy on
  DP-2. A later rerun was blocked by GNOME's locked screen (`GetActive=true`); the lock was not
  toggled. Visual placement, target-monitor capture exclusion, and hardware acceptance remain open.

## Historical integrated candidate — final local validation at `a6e26bf`

- Integrated milestone commit: `a6e26bf` (`Complete resident Watch and semantic MCP integration`),
  committed locally without pushing.
- Full workspace validation passed `blood check --all-errors`, **601/601** uncached tests, and
  `blood lint` with **0 findings**. The release build succeeded. Native C syntax, HUD event,
  20,000-case composition, private tray, and deterministic Wayland overlay checks pass. ASan/UBSan
  and standard Valgrind checks report zero errors; libdbus still-reachable allocations are documented.
- The acceptance/platform harness passes **52/52** cases. Item 29 executes a real isolated daemon
  start/status/logs/stop and SIGKILL recovery cycle; item 30 remains the intentional Windows/macOS
  failure, and items 31–35 remain hardware-pending.
- The final stress run passed **50/50** SIGKILL recovery cycles and **100/100** disposable-X11
  stop/resume cycles with **500/500** post-Stop mutations refused. Direct-latch measurements exclude
  CLI Resume process startup: idle and four-core-loaded runs passed with approximately **0.21–0.24 ms
  p95** and **48 ms maximum**, meeting the 50 ms p95 and 250 ms maximum release goals. The earlier
  **81 ms loaded p95** included the CLI Resume helper and is retained only as harness context.
- The installed release and source binary both have SHA-256
  `a0822437f45a0ff0191df1cb67fbdfd1fc0b2df63dd0250b08e4491cf841504b`. Installer install/uninstall
  smoke tests preserve configuration. The real profile installation also preserves the active config
  hash `7b8deaa04c2d34ff77969c55f4eaafce50947f87504e3eb7cabba0ff6fbf6831`.
- Real resident `ListeningStart` returned `active=true` with a worker PID, and `ListeningStop` returned
  `active=false`; no voice worker remained. OpenCode reports both `blooddrive` and `rea` connected.
  Basalt and OpenCode/REA processes remain running with the original **1,048,576-token** configuration.
- The installed HUD started and remained alive until the supervised timeout. Visual screenshot
  verification is still pending. The final self-check/doctor ran while GNOME was locked and failed
  capture after three attempts; the lock was not toggled. Earlier unlocked Wayland capture and native
  overlay protocol smoke results remain separately scoped.
- Process-backed HUD model discovery, resident task/voice IPC, observation-bound MCP receipts,
  streaming provider recovery, atomic screenshot publication, and portable voice paths are integrated.
  Guide annotations now publish/replace/clear through `Hud.update` with circle/label fidelity and
  source topology. Foreground ACP cancellation sends `session/cancel` and drains leader output without
  waiting on descendants. The pure passive Watch core covers scopes, digests, freshness, budgets, and
  reset transitions without injecting input. Focused suites pass: overlay **38/38**, MCP **36/36**,
  Watch **10/10**, and host **21/21**.
- Resident passive Watch configuration and daemon IPC now provide idempotent start/stop/status,
  supervised capture, cancellation, and no replay. Semantic AT-SPI targeting discovered **239 buttons**
  on the live GNOME bus, rejected a stale press, and completed a native Settings press. Recording now
  has bounded segments, atomic part-file finalization, and audio-mux support. Focused Watch/config/daemon
  suites pass **40/40**, semantic Wayland tests **45/45**, and recording publication tests **5/5**.
- The MCP catalog now exposes **17 tools**, including resident Watch start/stop/status and semantic
  AT-SPI button actions. Real daemon Watch start/duplicate/status/stop IPC passed without replay.
  Native AT-SPI smoke discovered **239 buttons**, rejected a stale press, and completed a native
  Settings press. The final locked GNOME portal denied capture, so the live MCP semantic observation
  smoke remains hardware-pending; the lock was not toggled.
- Native `wl_surface` presentation and the private SNI/DBusMenu tray have focused tests; target-monitor
  visuals, capture exclusion, physical audio, portal lifecycle, and multi-client sleep/wake/runtime-lock
  acceptance remain open.
- **Eight-hour supervised soak completed:** 480/480 one-minute samples passed with no daemon exit,
  stale marker, or orphan worker. RSS remained **9,612 KiB** and FD count remained **6** throughout
  (`min=max` for both). Evidence: `/tmp/opencode/blooddrive-soak.3rGWn9/soak-results.jsonl`.

**BloodDrive is not production ready.** The last fully verified 0.0.26 workspace passed
`blood check --all-errors`, **524/524** uncached tests, a release build, and `blood lint` with
**0 findings** under the documented allowances in `blood-lint.json`. The targeted acceptance/platform run passes
**52/52 harness cases**. Item 29 now passes through a real isolated daemon lifecycle; the baseline
retains one intentional Windows/macOS failure (item 30) and five hardware-pending workflows.

Earlier unlocked self-check/doctor cycles captured a real **1920x1080** frame successfully; three
consecutive cycles passed on the first attempt. Real MCP full-desktop captures were **7680x2920**
and changed between calls; DP-4, DP-5, and rotated HDMI-3 observations were captured with correct
labels. Those are historical results, not the final locked-run result. The active profile routes
Basalt/`mistral`; doctor continues to report its loopback probe as `credential=missing probe=404`.
The 36-byte portal restore token remains mode `0600` with unchanged SHA-256. GNOME lock state was
not toggled. DP-4 pointer movement and AT-SPI editor-buffer text insertion remain verified
historically; on-disk editor save, physical audio, Windows/macOS native backends, and the remaining
hardware workflows are not verified.

## Native desktop controller — commits `519785c` and `507077c`

- The X11/XWayland pill now has real expand, microphone, pause/resume, and emergency-stop controls.
  The expanded 11-tab panel provides Home, Task, Models, Voice, Desktop, Automation, Connections,
  Memory, History, Settings, and Diagnostics. Controls emit intents to the shared control plane; they
  do not simulate backend success.
- Final panel presentation is 780x960 with a smaller bold tab font and a shortened prompt hint;
  every tab label and the complete prompt instruction are readable in the installed build.
- The pill is draggable from any surface, including padding and non-expand buttons. Drag coordinates
  persist in `run/hud-position`, select the dropped monitor on restart, and survive panel expansion.
  XRandR placement now uses actual X11 root bounds, including DP-4, DP-5, rotated HDMI-3, fractional
  scaling, and negative origins. The final effective pill is 500x90 with 10-point DejaVu Sans Bold
  Xft text and an Xlib fallback.
- Native presentation preserves the previous X input focus through show, expand, close, and hide.
  A real ChatGPT focus check remained `0xc00004` through both transitions. Only the prompt editor
  takes keyboard focus; other panel content is click-through and the title bar remains draggable.
- First-run setup now discovers Basalt models and saves atomically. The real profile contains
  `basalt`/`mistral` for brain, decide, and speech, Piper TTS, and `ui.onboarding_completed = true`.
  Reopening `blooddrive ui` enters the normal console instead of setup.
- Provider discovery accepts Basalt/OpenAI `data` and `models` arrays plus Ollama `/api/tags` and
  `name`/`model` identifiers. `provider test` sends real inference for the selected role. Provider
  rename preserves routes, `keyless` survives edits, and bound providers cannot be removed.
- Daemon IPC v2 adds typed task, voice, configuration, activity, recording, diagnostics, provider,
  and local-approval operations while preserving stalled-client isolation, instance-scoped replay,
  request watermarks, and crash recovery. The later integrated candidate adds resident task and
  ListeningStart/ListeningStop ownership.
- The native confirmation gate publishes the exact pending prompt and accepts only a single-use,
  prompt-scoped local answer. Stop, Pause, timeout, stale answers, and missing runtime state refuse.
- Final validation: `blood check --all-errors` PASS, **524/524** uncached tests PASS, **0 lint
  findings**, release build PASS, native C event tests PASS, installer/shell/desktop checks PASS.
  The acceptance/platform harness remains **52/52** with its two explicit failures and five
  hardware-pending entries. Self-check/doctor captured **1920x1080** successfully.
- Real panel task submission completed a Basalt Plan turn with `applied: 0`; no desktop input was
  injected. Settings persisted `task_kind = "plan"` and `hud_opacity = 0.85`, and the native opacity
  property matched. OpenCode again reports `blooddrive` and `rea` connected.
- Remaining blockers: native `wl_surface`, KDE tray, verified Wayland capture exclusion, full
  three-monitor capture optimization, resident task/voice executors, sustained stress/soak tests,
  and Windows/macOS backends. BloodDrive remains a PC-control function for OpenCode/Basalt/Claude
  Code; it does not stop or replace the running Basalt inference server.

## Stop, voice, and conversation — commits `56c46f1` / `617e1a7`

- Emergency Stop now exits the floating HUD and stops `blooddrive.service`; the service reports
  **inactive** and shutdown no longer segfaults. Xft cleanup was corrected and simplified for process
  exit. Basalt inference remains running.
- Playback now keeps one `aplay` process open across the response instead of spawning one per 20 ms
  chunk. Simple backends retain the cancellable chunk path, while ALSA uses persistent playback.
- Voice turns retain up to eight conversation exchanges and remain open through normal inference and
  playback pauses. A live loop transcribed “Hi blood drive, can you open steam for me?” and continued
  through multiple model/desktop turns before a clean stop.
- Explicit `control.monitor_id = "DP-4"` fixed foreground-display targeting. BloodDrive’s MCP move and
  click reached the Steam profile control on DP-4; the profile URL was also opened through the
  allowlisted `xdg-open` action.
- Final uncached tests remain **524/524 PASS**, lint **0 findings**, and the release build passes.

## CHUNK 26 packaging delivered (historical `7dd0be3` review)

The earlier documentation/packaging review changed only `README.md`, `PARITY.md`,
`FEATURE_CHECKLIST.md`, `HANDOFF.md`, `install.sh`, `blooddrive.service`, and packaging
documentation. It did not edit `CHUNKS.md` or Blood/C source and did not commit. The worktree also
contained concurrent Blood edits from other workstreams; those changes were not part of that pass.

Earlier test counts and live results belong to the named verification runs and must not be used as
blanket acceptance evidence for later workspace edits.

### Packaging implementation details

- `install.sh` provides safe user-level `install`, `uninstall`, `build`, and `check` actions.
  Installation uses temporary files and atomic renames, detects Blood/compiler/`pkg-config` and
  native X11/Xtst/Xext/Wayland-client/D-Bus/libdrm build dependencies, and reports optional GNOME/voice
  runtime tools without blocking a prebuilt install.
- Before installing files, the script copies the complete existing
  `${XDG_CONFIG_HOME:-$HOME/.config}/blooddrive` directory to a user-only backup under
  `${XDG_CONFIG_HOME:-$HOME/.config}/backups/blooddrive/`. Settings, `env`, `credentials`, memory,
  and portal restore token are preserved.
- Default destinations are `$HOME/.local/bin/blooddrive` and
  `${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user/blooddrive.service`. `PREFIX`,
  `BLOODDRIVE_BIN_DIR`, and `BLOODDRIVE_SERVICE_DIR` are supported; XDG config/data homes are
  honored.
- `blooddrive.service` is a systemd **user** unit running `blooddrive daemon run` in the
  foreground. It restarts on failure and includes the project voice virtual environment in
  `PATH`. The installer enables the unit when a user manager is available and restarts it only if
  it was already active.
- Uninstall disables/stops the service when possible and removes only the installed binary and
  unit. Configuration, credentials, backups, data, and voice models remain in place.
- Release commands are documented in `README.md`: `blood check --all-errors`, `blood test`, and
  `blood build blooddrive.main --release -o blooddrive`. The installer wraps check/build as
  `./install.sh check`, `./install.sh build`, and `./install.sh install --build`.

## Verification results

### Physical microphone and audio capture — commit `6a174fc`

- A fresh five-second ALSA recording captured the user’s speech and faster-whisper transcribed
  **“Hello blood drive”** repeatedly, verifying physical microphone input rather than only synthetic
  fixtures. `doctor --test-microphone default` also captured 1000 ms with nonzero RMS and correct VAD
  state after the sample-count fix.
- ALSA capture now passes `-s <samples>` in both one-shot and cancellable paths, uses bounded
  `spawn_io` raw-pipe reads, and reports concrete audio diagnostics. Full uncached tests remain
  **493/493 PASS** with **0 lint findings**.
- A live interactive voice loop completed the full workflow: transcription `Hello blood drive`,
  Basalt summary `Hello! How can I help you with a blood drive?`, one completed utterance, and the
  spoken-response path without feedback errors. Earlier synthetic playback attempts are not used as
  evidence for this result.

### Integrated reliability milestone — commit `2c3f7c0`

- Daemon IPC now services stalled clients independently, scopes persistent replay by daemon instance,
  enforces per-client request watermarks, and rejects invalid scopes before mutation. Full uncached
  tests: **493/493 PASS**; full lint: **0 findings**.
- Offline voice composition rejects Echo engines, routes selected ALSA devices, retries microphone
  reconnects with diagnostics, and records monotonic latency samples. Voice/audio: **71/71 PASS**.
  Physical microphone/speaker verification remains hardware-pending.
- Native HUD states, model/task/confirmation content, and Guide canvas were captured on GNOME;
  Wayland capture exclusion remains `unknown`.
- The first-stop portal-delay fix avoids creating a session during input release. A 100-cycle MCP
  stop→click→text→drag→scroll regression passed with every mutation refused and local Resume between
  cycles: **p50 0.32 ms, p95 0.437 ms, maximum 2.329 ms**.
- Final audio-fixed installation matches SHA-256 `f90832fb18a5eb1477d93a8cfa80d7b29a70a8618c1c82b441281021b7ec7b15`;
  OpenCode remains connected. The earlier integrated recovery replaced PID `71181` with `71210`, and
  the final service start/stop check also passed.

### Native HUD acceptance — agent-verified workstream

- Native HUD captures verified **Listening, Thinking, Working, Paused, and Stopped**, retained
  model/task text, `CONFIRM` / `Delete this file?`, and the Guide annotation canvas after the
  map-order fix. Evidence: `/tmp/opencode/hud-states.png`, `hud-window-working.png`,
  `hud-window-confirm.png`, and `hud-window-guide.png`.
- HUD state/content tests: **27/27 overlay** and **18/18 TUI** tests passed; acceptance tests
  **35/35** passed. C syntax and owned lint checks passed.
- The capture probe returned `unknown` on Wayland and root capture was black. Capture exclusion is
  therefore **not verified** and is not claimed as production ready.

### CI and capture performance — commit `dd67909`

- Added `.github/workflows/blooddrive.yml`, pinned to Blood `v0.0.26`, covering compiler checks,
  uncached tests, lint, release build, native C syntax, installer/service verification, and diff hygiene.
- Real primary-Wayland benchmark (20 samples): minimum **73.97 ms**, median **100.41 ms**, p95
  **146.01 ms**, maximum **206.27 ms**, mean **109.24 ms**. This is near, but not uniformly below,
  the 100 ms target.
- Full-three-monitor `desktop_observe` benchmark (20 samples, 64 px output): median **1665.88 ms**,
  p95 **1990.70 ms**, maximum **7215.14 ms**. Full-desktop capture remains an optimization blocker;
  these numbers include portal capture and observation/PNG work and are not primary-monitor numbers.
- The first interactive stop test exposed portal session creation during input release. A
  side-effect-free live-session query and best-effort X11 release are implemented and native-smoke
  tested; integrated stop-latency verification is pending the current agent edits settling.
- A persistent per-stream GStreamer cache was reviewed and rejected: all children would share one
  PipeWire connection, risking protocol/frame interleaving. The proven one-shot capture path remains
  in place; full-desktop optimization is still open.

### Installation and OpenCode acceptance — commit `cfeef73`

- `install.sh install` created a configuration backup and installed the tested binary at
  `/home/gumbyj/.local/bin/blooddrive` plus the user service. Source and installed SHA-256 matched:
  `301a8d62763afce736e5873fd3bdb02b6ecb9906d988bb53e14a9e05ca3c1160`.
- The installed executable returned a real 1920x1080 MCP `screen_capture` image. OpenCode now shows
  both `blooddrive` and `rea` connected after updating only the BloodDrive executable/cwd in
  `~/.config/opencode/opencode.json`; existing providers, model settings, permissions, REA config,
  and sessions were preserved. The app-level OpenCode API call returned `MCP Apps are not enabled`
  and was not retried by changing session permissions.
- systemd start/status/stop passed. SIGKILL recovery replaced PID `47212` with `47239`, and the
  service was stopped cleanly afterward.

### Multi-monitor input acceptance — commit `cfeef73`

- Real MCP normalized motion reached the expected centers on every connected display: DP-4
  `(6912,1728)`, DP-5 `(1920,2376)`, and rotated HDMI-3 `(11424,3136)`. Left click, right click,
  and scrolling completed without tool errors on all three. These are named hardware results;
  drag selection and repeated application-focus acceptance remain separately scoped.

### Native editor acceptance — commit `cfeef73`

- The AT-SPI shim now tracks Ctrl+A, selects the editable document, and uses
  `EditableText.SetTextContents` for the following insertion. It also explicitly grabs focus for the
  editable text box and before Ctrl+S. C syntax checks, compiler checks, all **474/474** tests, lint,
  and the release build pass.
- A disposable GNOME Text Editor accepted the confirmed Basalt actions and saved exactly
  `BloodDrive final acceptance 2026-12-30.` Reopening and inserting another marker preserved the
  saved sentence, verifying on-disk persistence. Later attempts were occasionally stolen by Firefox
  Save As dialogs; native focus targeting remains a hardware limitation, not a claim of universal
  multi-window reliability.

### Authority, confirmation, and live-capture evidence — `0f2e5a9` / `0233f34`

- Cross-process execution claims use a kernel-locked raw descriptor. Independent engine instances
  exclude one another, and MCP mutations refuse input while a CLI claim is held; releasing the claim
  permits the next action. Sensitive MCP text, printable-key chords, paste/save chords, Shift+Insert,
  and drags fail closed until genuine local confirmation.
- Observation labels now follow the requested monitor and honest fallback. Real MCP captures verified
  full-desktop **7680x2920** images with different hashes, plus DP-4, DP-5, and rotated HDMI-3 frames.
  Unknown DP-3 falls back to DP-5 rather than being mislabeled.
- Three consecutive self-check/doctor cycles passed first-attempt **1920x1080** capture. The acceptance
  harness remains **52/52** with its original two explicit failures and five pending hardware entries;
  these named live results do not erase the other pending workflows.
- Verification on the final source: compiler PASS, uncached tests **474/474 PASS**, lint **0 findings**,
  release build PASS, packaging shell checks PASS. No push was performed.

### Cancellation propagation increment — commit `d3c4c61`

- MCP primitive execution now receives the real shared control-file path, so stop/pause is checked
  inside flat tools and `desktop_act`, not only before dispatch. Waits poll the same latch.
- The regression covers click, text, drag, scroll, and flat-tool calls after `session_stop`; local
  Resume permits subsequent mutations. `open_url` now requires the exact `xdg-open` argv allowlist.
- Verification: compiler PASS, uncached tests **470/470 PASS**, lint **0 findings**, release build PASS.
  The rebuilt self-check/doctor again report GNOME capture unavailable after three attempts.

### Parity integration milestone — commit `383ee66`

- Local `remember`, `write memory.md`, `append memory.md`, and reset commands persist or reset
  execution state without calling the model; memory and task kind survive reset.
- `profile_config_dir()` now centralizes the BloodDrive-specific settings/credentials/memory
  directory. CLI, daemon, model credential resolution, doctor, and local commands use it; the XDG
  root remains the parent for the portal restore token.
- `[boundaries]`/`[privacy]` decoding and preservation, fail-closed app identity and password-manager
  protection, IPC v2 envelopes, persistent result replay, idempotency, and foreground-agent lifecycle
  changes are integrated.
- Portal fd ownership, cleanup/reconnect, region-origin arithmetic, RGBA rescaling, and monitor
  layout pairing are implemented. C/fd/region smoke tests and 37 Wayland tests pass; real consent-driven
  multi-monitor capture remains hardware-unverified.
- MCP flat mutations and `desktop_act` now peek the shared control latch. Stop refuses subsequent
  click/text/drag/scroll actions, releases inputs, interrupts waits, and requires local Resume.
  Engine task authorization also enforces `blocked_actions` before dispatch.
- Verification on this source: `blood check --all-errors` PASS; uncached `blood test` **469/469 PASS**;
  `blood lint` **0 findings**; release build PASS (the existing release `dbg` warning remains);
  acceptance/platform harness **52/52** with the documented expected failures/pending hardware.
- `bash -n install.sh` and `shellcheck -x install.sh` PASS. The rebuilt `self-check` and `doctor`
  both report GNOME capture failure after three attempts; no hardware success is claimed.

### Current integrated run — commit `b659647`

- `blood check --all-errors --db /tmp/opencode/dd-lead-026.db`: **PASS**.
- `BLOOD_NO_VERDICT_CACHE=1 blood test --db /tmp/opencode/dd-lead-026.db`: **450/450 PASS**.
- `blood build`: **PASS** (`blooddrive.main -> blooddrive`; release `dbg` warning remains).
- `blood test acceptance_tests.blood desktop_platform_tests.blood --show-output`: **52/52 PASS**.
  The report contains 28 scripted Pass results, two explicit Fail results (29-30), and five
  Pending-Hardware results (31-35).
- `blood lint --db /tmp/opencode/dd-lead-026.db`: **PASS** (`ok: 0 lint findings`) under the documented allowances.
- Latest self-check before the input fix: backend `wayland`, `capture_ok:false`, three failed
  capture attempts, `input_injection:true`, `physical_input_monitoring:false`.
- GNOME was left unlocked at the user's request; the 36-byte portal token remained mode `0600`.

### Editor input acceptance

- `XWarpPointer` replaced the non-moving XTEST motion path in the X11 backend and Wayland fallback.
- With temporary `monitor_id = "DP-4"`, normalized `(0.2704,0.2604)` moved the pointer to
  `(5500,899)` inside the temporary editor.
- Wayland `type_text` used AT-SPI `EditableText.InsertText` and inserted
  `BloodDrive X11 acceptance` into the editor buffer. The buffer was read back successfully.
- The editor's on-disk save was **not** verified: the keyboard save shortcut was ignored.

### Lint policy

`blood-lint.json` disables only three intentional rule classes: `sleep_in_test` for real-process
wait loops, `swappable_str_params` for the existing public provider role/model APIs, and
`unwired_export` for public integration/test seams still being connected to native backends. No
other lint rules are disabled. The resulting `blood lint` report is `ok: 0 lint findings`.

### Last full integrated run (historical evidence)

The verification log for commit `7dd0be3` records `blood check --all-errors` passing, an uncached
`blood test` passing **383/383** project tests, and a successful release build. This packaging pass
did not run `blood build` (the integration lead owns integration builds). Those historical results
do not make the current workspace production ready.

Named native/integration results from that log remain separately scoped:

- native X11/XWayland HUD presentation and hiding during a real Basalt plan;
- OpenCode 2.7.0 connection to `blooddrive` and `rea`, with `move_cursor` and `screen_capture`
  calls;
- real offline Piper synthesis and faster-whisper transcription of `Hello Blood Drive`;
- scripted first-run and retained `blooddrive ui` consoles accepting `q` and exiting 0.

### Packaging-pass checks

- `bash -n install.sh`: **PASS**.
- `shellcheck -x install.sh`: **PASS**.
- `install.sh --help`: **PASS**.
- Fake-`blood` argument wiring for `check` and `build`: **PASS** (including the `--release` build
  arguments; no real build was invoked by this check).
- Isolated temporary-home install/backup/uninstall smoke: **PASS**. The test verified the binary,
  config backup, custom service executable path (including spaces), generated unit verification,
  source-path safety, and preservation of config/credentials/data/models after uninstall.
- `systemd-analyze --user verify` on the generated unit: **PASS**; the host emitted an unrelated
  warning for `spice-vdagent.service` (`StandardError` in `[Install]`).
- `blood check --all-errors --db /tmp/opencode/dd-packaging.db`: **PASS**.
- `blood test --db /tmp/opencode/dd-packaging.db`: **NOT GREEN on the concurrently edited workspace**.
  The latest attempt listed 389 tests, executed 387, passed 386, failed 1, and refused 2. The failure
  was `blooddrive.daemon.failed start reaps the process group and supports spaced paths`; the two
  refusals were in `daemon.blood` (`clear_marker` closure diagnostics at lines 1115/1119 and an
  unconsumed runtime `lock` at line 1262). That source is outside this packaging ownership and was
  not changed here. Re-run the full suite after the daemon edit settles; the historical 383/383
  result above is not a current-test pass.

No hardware run was performed for this packaging pass. GNOME portal inhibition, region-origin
capture/cropping, pointer-stream selection, and independent per-monitor input remain pending.

## First blocker: GNOME portal sessions and the region refactor

### GNOME session inhibition

`xdg-desktop-portal-gnome` inhibits new RemoteDesktop sessions while earlier sessions are still
live. `blooddrive_portal.c` registers process-exit cleanup that calls the portal session's `Close`
method before releasing the private bus connection and authorized PipeWire descriptor.

Still required on GNOME hardware:

- Start and close repeated BloodDrive processes and verify that no earlier session inhibits the
  next one.
- Exercise portal denial, user cancellation, session closure, stale restore tokens, and reconnect.
- Verify cleanup on normal returns, early errors, and explicit session close in addition to the
  process-exit cleanup.
- Keep the restore token in `$XDG_CONFIG_HOME/blooddrive/portal_restore_token` (or
  `~/.config/blooddrive/portal_restore_token`) with mode `0600`.

### Region capture is not live-verified

One historical live run, before the region refactor, consumed all three portal streams. Two MCP
full-desktop PNGs were reported as 7680x2560, non-black, and different between calls. Those results
do not verify the current region code.

The current implementation accepts a desktop origin, crops/composites intersecting streams, and
selects the pointer-motion stream under a desktop point. It is implemented but **not live-verified**.
Verify full-desktop and per-monitor captures, negative origins, gaps between monitors, and scaled or
rotated displays after the refactor.

### Multi-monitor input

Portal RemoteDesktop Notify paths and XTEST fallback exist. Independent clicks, movement, dragging,
scrolling, and typing still need acceptance on every monitor. Actual user takeover on native
Wayland windows also remains unverified.

## Remaining integration priorities

1. **Control and safety:** route every CLI/MCP/daemon mutation through the permission engine;
   integrate genuine local confirmation and fail-closed window identity. The pointer-following fake
   regression now passes; verify multi-step tasks on the real desktop.
2. **Configuration:** the scripted preservation round trip passes. Prove the live CLI path retains
   comments, aliases, logging, provider headers, and blocked/private/region settings through edits.
3. **Voice:** keep EchoSTT/EchoTTS for tests only. The offline Piper/faster-whisper round trip is
   verified; verify physical microphone/speaker operation, microphone reconnect, spoken barge-in,
   and mid-task stop.
4. **Models:** connect the required decide/motor/verify roles, use streaming where intended, apply
   `vision_max_edge` to outgoing requests, and add provider failover and verification.
5. **Daemon and MCP:** the current 450-test suite is green and real systemd/SIGKILL recovery passed;
   finish sustained multiple-client, persistent-session, runtime-lock, response-envelope, and full
   workflow-parity acceptance.
6. **OpenCode and other hosts:** the OpenCode 2.7.0 registration and tool calls are verified;
   verify backup/rollback and live discovery for remaining hosts and presets.
7. **UI and i18n:** the native X11/XWayland HUD is verified; add tray/native `wl_surface` rendering,
   visible Guide annotations, full interactive TUI/settings acceptance, complete translations, and
   localized CLI output.
8. **Missing subsystems and acceptance:** foreground agent launching/supervision needs sustained
   acceptance, session events need production emission audit, and recording/export need sustained
   live acceptance. Windows/macOS contracts and unavailable layers are implemented and tested, but
   their native backends and end-to-end release acceptance remain incomplete.

## Definition of done on this desktop

A feature is production ready only when the same current workspace passes all applicable gates:

1. It sees native Wayland windows and captures the requested full or regional desktop area.
2. It finishes a multi-click task using Basalt with working local confirmation.
3. It stops on pointer movement or a spoken stop command, including mid-task, and releases inputs.
4. It recovers from GNOME portal inhibition, denial, closure, and reconnect without stale sessions.
5. It shows listening/working state through a native HUD or an explicitly documented fallback.
6. It preserves all settings after config changes.
7. Real STT/TTS and audio interruption pass hardware tests.
8. Build, check, test, lint, integration, packaging, and third-party notice reviews all pass.

Passing unit tests, one historical live smoke test, a successful release build, or a successful
installer smoke test is not sufficient on its own.
