# BloodDrive

**DeskDive ported to the [Blood](https://github.com/anomalyco/blood) language.**

[DeskDive](https://github.com/lymvista/blooddrive) is a native desktop-control agent: it gives AI
models and coding agents desktop eyes and hands — screen capture, mouse/keyboard injection, an MCP
server, a floating HUD, voice and a resident daemon. This repository is a complete reimplementation
of that feature set in Blood, a safe systems language with zero `unsafe`, typed effects, ownership
checking and a self-hosting compiler.

## Why Blood

- **Typed effects everywhere.** Every function declares the services it uses (`needs`) and what it
  can fail with (`fails`); the desktop backend, audio and model providers are services, so tests
  swap in `Fake`/`Silent`/stub layers with `provide { ... }` — no trait objects, no mocking crates.
- **Incremental checks.** `blood check`/`blood test` reuse earlier results, which keeps the
  iterate-fix loop fast on a port this size.
- **One binary, native speed.** Same target as the Rust original: a stripped native binary, no
  Electron, no VM.

## Status

The port is phased; see [`FEATURE_CHECKLIST.md`](FEATURE_CHECKLIST.md) for the module-by-module
map from the Rust tree to Blood files. Landed and green:

| Area | Blood files | Notes |
|---|---|---|
| Desktop backend | `desktop.blood`, `desktop_x11.blood` + `blooddrive_x11.c`, `desktop_fake.blood` | X11 root-window capture (RGBA8 via a small C shim), XTEST input injection, EWMH foreground window; deterministic `Fake` backend for tests/headless |
| Config v2 | `config.blood`, `credentials.blood` | TOML schema (providers, 5 routing roles, control, ui, privacy subset), env file, credentials store, profile memory |
| CLI | `cli.blood` | `@derive(cli.Command)` — every DeskDive subcommand |
| Dispatch | `main.blood`, `doctor.blood` | exit codes, JSON/text output, `self-check`, `doctor`, bench reports |
| Models | `models.blood` | provider resolution, OpenAI-compatible brain chat with vision (PNG data URLs) |
| Control | `control.blood` | run/plan/guide task kinds, model-JSON action parsing, capture→brain→act loop with limits and user-interrupt |
| Logging / telemetry / session | `logging.blood`, `telemetry.blood`, `session.blood` | log specs + rotation, JSONL usage ledger, X11/Wayland/headless detection |
| MCP + hosts | `mcp_server.blood`, `connect.blood` | stdio MCP server with desktop tools; register/disconnect for 6 coding-agent hosts |
| Audio | `audio.blood` | device enumeration, capture/playback, wake-word gating |

## Build

Requires [Blood](https://github.com/anomalyco/blood) 0.0.26+ and Clang 16+.

```sh
blood check          # incremental type/effect check
blood test           # unit + Fake-backend integration tests
blood build blooddrive.main -o blooddrive
./blooddrive self-check
./blooddrive doctor
```

The X11 backend links `libX11` and `libXtst` (the small C shim `blooddrive_x11.c` converts
`XImage` pixels to RGBA8 and reads window properties).

## CLI

```text
blooddrive run [--prompt TEXT] [--text-only] [--transcript] [--headless] [--task-kind run|plan|guide]
blooddrive plan | guide          # same options, no side effects
blooddrive mcp [--print-config]  # stdio MCP server with desktop tools
blooddrive self-check            # capture + input + pointer probe
blooddrive doctor [--auth] [--all-routes]
blooddrive config show | block-app | private-app | block-region | migrate
blooddrive provider list | add | edit | remove | route | test
blooddrive credential list | set | remove
blooddrive memory list | add | forget | edit | reload
blooddrive connect <host> | disconnect <host>
blooddrive usage | history | bench | session | stop
```

## Provenance

Port of DeskDive v0.5.2 (MIT OR Apache-2.0) by lymvista. The original's architecture —
`DesktopBackend`/`Driver` split, role-based model routing, file-based control plane, observation
capture — is preserved; Blood's services replace Rust traits, and its effects replace `Box<dyn
Error>` plumbing. Pre-alpha language caveat: Blood is early pre-alpha with no backward
compatibility before 1.0, and its crypto/TLS are unaudited.
