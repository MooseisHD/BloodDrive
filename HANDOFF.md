# BloodDrive handoff: bugs and finish order

Snapshot: 2026-12-29 23:39, last commit `abb6443` plus uncommitted work. The tree was being
edited while this was written, so re-run `blood check --all-errors` and trust that over the
counts and line numbers here.

## State

- Last commit: `blood check` passes, `blood test` 104/104 (run on an exported copy).
- Current tree: does **not** compile. 44 diagnostics, 36 definitions refused:

  | File | Diagnostics |
  |---|---|
  | `voice.blood` | 25 |
  | `models.blood` | 8 |
  | `voice_tests.blood` | 6 |
  | `models_tests.blood` | 3 |
  | `control.blood` | 1 (`run_session_with_records` needs `std.tasks.Tasks`, line 764) |
  | `engine.blood` | 1 (`ObservationLedger.issue_at`, line 431) |

  The compiler stops at the first failure in each definition, so expect more after these.
- Earlier scratch build without `engine` and `voice`, using the committed `models`: 159/159 tests
  passed. So `overlay`, `tui`, `i18n` and `policy` were healthy at that point.
- `engine.blood` and `voice.blood` are not used by the app yet. `overlay`, `tui` and `i18n` are
  not connected either.

## Bugs

### 1. Screen capture is all black on GNOME Wayland

The committed X11 shim captured 12864x5120 with 0.000% non-black pixels (measured in memory on
this machine). XWayland's root window does not contain native Wayland windows.
`blooddrive self-check` still reports `capture: ok`.

- Make `self-check` and `doctor` fail or warn on an all-black frame.
- The real fix is step 3 below.

### 2. The agent's own pointer moves are treated as a user takeover

`control.blood` (around line 906) compares the pointer with where it was at the end of the
previous turn. Actions run in between, so two turns that click in different places should end
the session with `stopped: the user took over the pointer`. Found by reading the code, not run.

- Tests miss it because `desktop.Fake.pointer()` always returns the screen centre, whatever
  `move_to` was called with.
- Suggested fix: take the baseline after the agent's actions, and compare it just before the
  next turn's actions are applied.
- Regression test: a backend whose pointer follows `move_to`; two turns moving to different
  points must not stop. Keep the existing "a moved pointer stops the session" test passing.

### 3. `blooddrive_wayland.c` will not work on GNOME

It captures with `wlr_screencopy_manager_v1`, which GNOME (Mutter) does not provide. It is also
not listed in `package.blood`, and there is no `desktop_wayland.blood` yet.

## Finish order

1. Get the tree compiling and tests green, then commit.
2. Fix bug 2 with its regression test.
3. GNOME capture and input through XDG desktop portals: `ScreenCast` (PipeWire stream) for
   capture, `RemoteDesktop` for pointer and keyboard. `WAVE3.md` contract N names ScreenCast
   but not RemoteDesktop. Keep wlr-screencopy only for wlroots compositors, if wanted.
4. Route every action (CLI, MCP, voice) through `blooddrive.engine`, with a local confirm
   dialog that MCP cannot approve.
5. Add `engine_tests.blood` (none exists). `policy` has inline tests, and `voice_tests.blood`
   does not compile yet.
6. Connect speech-to-text and text-to-speech, then the HUD window and TUI loop.
7. Test on this machine: capture, input injection, and a live run against the local Basalt
   model. None of input or a live model run has been checked.
8. Only if full DeskDive parity is wanted: daemon/host, recording, semantic (AT-SPI), surface,
   shell, tray, macOS, Windows.

Suggested scope: finish steps 1-7 for a solid Linux assistant before any of step 8.

## Housekeeping

- `README.md` and `FEATURE_CHECKLIST.md` link to `github.com/lymvista/blooddrive`; upstream is
  `github.com/lymvista/deskdive`.
- `README.md` and the last commit message describe the port as complete. It is not.
- No license files, although this ports MIT OR Apache-2.0 code.
- `AGENTS.md`, `ARCHITECTURE.md` and `WAVE2.md` point at `/tmp/opencode/blooddrive` for the
  Rust source; the clone is at `/tmp/opencode/deskdive`. Anything in `/tmp` may not survive a
  reboot.
