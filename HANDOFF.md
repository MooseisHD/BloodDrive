# BloodDrive handoff: verified state and what to fix

Checked 2026-12-30 00:36 against commit `524e6c0` (clean tree, matches `origin/main`).

## Do not start phase 9 or 10 yet

Fix items 1 to 4 below first. For each, add a test that fails before the fix and passes after.

## Confirmed from the session report

- `blood check` is clean, 270/270 tests pass, lint has 2 `unwired_export` warnings, the binary
  builds.
- `daemon start`, `status`, `stop` work (run in an isolated data directory, nothing left over).
- MCP `tools/list` returns 14 tools.
- A `plan --headless` run against Basalt completed in about 1 s.

## Fix first

### 1. The agent's own pointer moves still count as a user takeover

`control.blood` around line 685. `last_observed_pointer` is set only at the start of a turn,
**before** the actions, so the next turn compares against a position the agent has since moved
away from. The comment there says this is fixed; it is not.

Reproduced on `524e6c0`: a fake whose `pointer()` follows `move_to`, one `move` per turn,
`max_task_responses = 3`. Expected `result.turns == 3` and `!result.stopped_by_user`; got
`turns == 1`. The existing regression test passes only because `CountingFake.pointer()` never
changes.

- After the model replies and before applying its actions, compare the pointer with the
  baseline. After applying them, set the baseline again.
- Not verified: XWayland may not report pointer movement over native Wayland windows, so
  takeover may not be detected on GNOME. Test on the real desktop.

### 2. Screen capture and portal input verification

The native portal path now retains the `OpenPipeWireRemote` descriptor and passes it to
`pipewiresrc fd=0`, selecting each stream with `target-object=<pipewire-serial>`. Live
`self-check` consumed frames from all three monitors and reported `capture: ok`; two real
MCP full-desktop PNGs were 7680x2560, non-black and changed between calls. Per-monitor
capture now crops the requested region rather than resampling the whole desktop.

Still verify on the real desktop: independent clicks, movement, dragging, scrolling and typing
on every scaled/rotated monitor; reconnect after portal denial/closure; and actual user takeover.
The restore token remains in `$XDG_CONFIG_HOME/blooddrive/portal_restore_token` (or
`~/.config/blooddrive/portal_restore_token`) with mode `0600`.

### 3. Voice can act on noise, and cannot be stopped mid-task

- `stt_engine = "echo"` is selectable in real config. `EchoSTT` ignores speech and picks
  "hey dive", "click save" or "open the browser" from loudness, and the loop defaults to run
  mode. The reported "live voice" test used this stand-in, so speech recognition is untested.
  Keep `EchoSTT` for tests only.
- `voice_loop` listens, then blocks in `run_session`, then speaks. A spoken "stop" is not heard
  while a task runs.
- The default `stt_engine = "local"` points at port 8178, where nothing is listening.

### 4. Saving config deletes settings (defect 10 is not fixed)

`config block-app x` on a test file lost the comment, `[aliases.phrases]`, `[logging]` and
`[providers.local.http_headers]`. Carry unknown tables and keys through.

## Smaller faults

- `blooddrive mcp` now sends `mcp server stopped` to stderr; stdout carries only JSON-RPC.
  Verify the shutdown round trip after the next integration build.
- `daemon_start` still needs direct subprocess execution or correct quoting for paths with spaces.

## Built but not reachable from the app

- Engine: only `HoldRegistry` is used. No confirmation gate, permissions, claims, stale-screen
  check or eased motion. MCP must not be able to approve a confirmation.
- UI: the HUD and tray draw nothing. `blooddrive ui` prints one static frame, then runs an
  ordinary prompt session. `i18n` is not used by the app.
- Models: streaming exists but the run loop only calls `brain_chat`.

## Done means, on this desktop

1. It sees native Wayland windows.
2. It finishes a task of several clicks using Basalt.
3. It stops when the user moves the mouse or says "stop", including mid-task.
4. It asks before a destructive action.
5. It shows that it is listening or working.
6. It keeps settings after a config change.

## Housekeeping

- The GitHub repository is **public** with no license files, although it ports MIT OR
  Apache-2.0 code. Add upstream's license and notice files.
- `PARITY.md`: re-check "done" and "hardware verified" rows against the items above.
- `README.md` links to `github.com/lymvista/blooddrive` (upstream is
  `github.com/lymvista/deskdive`) and shows `run --prompt`; the CLI takes a positional
  `[PROMPT]`.
