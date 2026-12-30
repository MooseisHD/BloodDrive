# BloodDrive handoff: what is left

Snapshot: 2026-12-30 00:20, last commit `d2bacc2` plus uncommitted work. Agents were still
editing, so trust a fresh `blood check --all-errors` over the counts and line numbers here.

## State

- Commit `d2bacc2`: tests 260/260 pass, but `blood check` refuses one definition
  (`overlay.blood:823`, `hud_for_options`: `HudRecorder.show` argument 2 needs `.clone()` or
  `move`).
- Working tree: 15 diagnostics, mostly in the new `daemon.blood`, `host.blood` and
  `engine_tests.blood`. 263 tests pass, 3 are refused. It still builds.
- `engine`, `voice`, `tui` and `i18n` are not referenced by `main`, `control`, `mcp_server`,
  `doctor` or `cli`. Passing unit tests does not mean a feature works in the app.

## Fix first

### 1. The agent's own pointer moves still count as a user takeover

`control.blood` around line 682. `last_observed_pointer` is set only at the start of a turn,
**before** the actions, so the next turn compares against a position the agent has since moved
away from. The comment there says this is fixed; it is not.

The existing test "regression: the agent's own pointer moves are not a user takeover" passes
only because `CountingFake.pointer()` never changes.

Reproduced on `d2bacc2`: a fake whose `pointer()` follows `move_to`, one `move` per turn,
`max_task_responses = 3`. Expected `result.turns == 3` and `!result.stopped_by_user`; got
`turns == 1`.

- Fix: after the model replies and before applying its actions, compare the pointer with the
  baseline. After applying them, set the baseline again.
- Add that pointer-following fake as the regression test. Keep "a moved pointer stops the
  session as a user interrupt" passing.
- Not verified: on GNOME, XWayland may not report pointer movement over native Wayland windows.
  If so, this detection cannot see the user there at all. Test it on the real desktop.

### 2. Screen capture is black on GNOME Wayland

`self-check` reports `backend: wayland`, `capture: ok (1920x1080)` and a note that the frame is
all black. GNOME takes the X11 root fallback, which does not contain native Wayland windows.
`blooddrive_wayland.c` uses `wlr_screencopy_manager_v1`, which GNOME (Mutter) does not provide.

- Implement XDG desktop portals: `ScreenCast` (PipeWire stream) for capture and
  `RemoteDesktop` for pointer and keyboard. Both are only documented seams today.
- Report `capture: failed` for an all-black frame, not `ok`, and reword the note: it says "the
  Wayland backend reports real capture" while running the Wayland backend.

### 3. Saving config deletes settings

`blooddrive --config <file> config block-app x` on a test file lost the comment,
`[aliases.phrases]`, `[logging]` and `[providers.local.http_headers]`. `encode_config` rebuilds
the file from the known fields only.

- Edit the parsed document in place, or carry unknown tables and keys through.
- Regression test: load, change one setting, save, and compare everything else.

## Areas in progress

| Area | Needed |
|---|---|
| Engine | Send the run loop and MCP tools through `blooddrive.engine`. Until then its confirmation gate protects nothing. MCP must not be able to approve. |
| UI | A real HUD window (`NullHud` draws nothing) and tray (`NullTray`). A TUI loop: `blooddrive ui` currently runs a task prompt. Use `i18n` from the app. Show `overlay_annotate` shapes. |
| Models | The run loop only calls `brain_chat`. Use streaming and model discovery, or drop the claim. Gemini is unsupported. |
| Voice | A voice command or loop in the app. No speech engine was found here: `whisper-cli`, `piper` and the `faster_whisper` module are missing, and nothing answers on port 8178. |
| Config | Fix 3. Add aliases, shells, logging, the rest of privacy, and screenshots. There is no `~/.config/blooddrive/blooddrive.toml` on this machine, so the brain provider is unset by default. |
| Daemon / host | Being written. Get it compiling, then wire the `daemon` commands, which still print "lands in phase 3". |

Basalt answered on `http://127.0.0.1:8081/v1/models` (HTTP 200).

## Not built yet

Session recording, the session event stream (both still print "lands in a later phase"),
accessibility tree (AT-SPI), surface, macOS, Windows.

## Done means, on this desktop

1. It sees native Wayland windows.
2. It finishes a task of several clicks using Basalt.
3. It stops when the user moves the mouse or says "stop".
4. It asks before a destructive action.
5. It shows that it is listening or working.
6. It keeps settings after a config change.

Connect and test what exists before adding more. Start with fixes 1 and 2. Leave macOS and
Windows out unless full DeskDive parity is wanted.

## Housekeeping

- `PARITY.md`: re-check its "done" and "hardware verified" rows. X11 capture is marked verified
  although the captured frame was black, and XTEST input cites `self-check`, which only reads
  the pointer.
- `README.md` links to `github.com/lymvista/blooddrive`; upstream is
  `github.com/lymvista/deskdive`.
- No license files, although this ports MIT OR Apache-2.0 code.
- Some docs point at `/tmp/opencode/blooddrive`; the Rust clone is at `/tmp/opencode/deskdive`.
  Anything in `/tmp` may not survive a reboot.
