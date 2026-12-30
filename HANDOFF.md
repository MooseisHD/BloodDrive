# BloodDrive handoff: current state and next work

Documentation/packaging review: 2026-12-30. HEAD at review: `7dd0be3`.
This pass changed only `README.md`, `PARITY.md`, `FEATURE_CHECKLIST.md`, `HANDOFF.md`,
`install.sh`, `blooddrive.service`, and packaging documentation. It did not edit `CHUNKS.md` or
Blood/C source and did not commit. The worktree also contains concurrent Blood edits from other
workstreams; those changes are not part of this packaging pass.

**BloodDrive is not production ready.** Earlier test counts and live results belong to the named
verification runs and must not be used as blanket acceptance evidence for later workspace edits.

## CHUNK 26 packaging delivered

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
   integrate genuine local confirmation and fail-closed window identity. Add/run the pointer-following
   fake regression and verify multi-step tasks on the real desktop.
2. **Configuration:** review the atomic preservation and unknown-key/migration changes. Prove that
   comments, aliases, logging, provider headers, and blocked/private/region settings survive edits.
3. **Voice:** keep EchoSTT/EchoTTS for tests only. The offline Piper/faster-whisper round trip is
   verified; verify physical microphone/speaker operation, microphone reconnect, spoken barge-in,
   and mid-task stop.
4. **Models:** connect the required decide/motor/verify roles, use streaming where intended, apply
   `vision_max_edge` to outgoing requests, and add provider failover and verification.
5. **Daemon and MCP:** finish Unix-socket protocol behavior, multiple clients, persistent sessions,
   crash recovery, runtime locks, response envelopes, and full workflow parity. Re-run the full
   suite after the current `daemon.blood` edit is complete.
6. **OpenCode and other hosts:** the OpenCode 2.7.0 registration and tool calls are verified;
   verify backup/rollback and live discovery for remaining hosts and presets.
7. **UI and i18n:** the native X11/XWayland HUD is verified; add tray/native `wl_surface` rendering,
   visible Guide annotations, full interactive TUI/settings acceptance, complete translations, and
   localized CLI output.
8. **Missing subsystems and acceptance:** foreground agent launching/supervision needs sustained
   acceptance, session events need production emission audit, recording/export need live acceptance,
   and Windows/macOS and end-to-end release acceptance remain incomplete.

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
