# BloodDrive handoff: current state and next work

Documentation review: 2026-12-30. HEAD at review: `2cf0b81`.
`main.blood` already contained uncommitted integration changes; they were not edited in this
documentation pass. No build, test, lint, hardware run, or commit was performed for this update.

**BloodDrive is not production ready.** Earlier test counts and live results belong to earlier
workspace states and must not be used as current acceptance evidence.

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
   integrate genuine local confirmation and fail-closed window identity. Add/run the pointer-following
   fake regression and verify multi-step tasks on the real desktop.
2. **Configuration:** review the atomic preservation and unknown-key/migration changes. Prove that
   comments, aliases, logging, provider headers, and blocked/private/region settings survive edits.
3. **Voice:** keep EchoSTT for tests only. Verify real local STT and TTS with a microphone and
   speaker, microphone reconnect, spoken barge-in, and mid-task stop. Echo stand-ins are not speech
   recognition or synthesis.
4. **Models:** connect the required decide/motor/verify roles, use streaming where intended, apply
   `vision_max_edge` to outgoing requests, and add provider failover and verification.
5. **Daemon and MCP:** finish Unix-socket protocol behavior, multiple clients, persistent sessions,
   crash recovery, runtime locks, response envelopes, and full workflow parity.
6. **OpenCode and other hosts:** verify backup/rollback and live discovery; registration tests alone
   are not integration acceptance.
7. **UI and i18n:** add native HUD/tray rendering, visible Guide annotations, the interactive TUI
   console, complete translations, and localized CLI output.
8. **Missing subsystems:** foreground agent launching/supervision, session events, recording,
   screenshot export, external surfaces, macOS, Windows, and release packaging remain incomplete.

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

Passing unit tests, one historical live smoke test, or a successful build is not sufficient on its
own.

## Housekeeping completed in this documentation pass

- Added upstream `LICENSE-MIT` and `LICENSE-APACHE` texts under the dual **MIT OR Apache-2.0**
  license and added `NOTICE` with DeskDive attribution and modification notices.
- Corrected the upstream repository to `lymvista/DeskDive`.
- Corrected task examples to use positional `[PROMPT]`, not `--prompt`.
- Separated implemented, compiled, unit-tested, integration-tested, hardware-verified, and
  production-ready status in `README.md`, `PARITY.md`, `FEATURE_CHECKLIST.md`, and this handoff.
