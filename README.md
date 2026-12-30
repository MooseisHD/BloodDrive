# BloodDrive

**BloodDrive is an in-progress Blood port of [DeskDive](https://github.com/lymvista/DeskDive).**

DeskDive is a native desktop-control agent: it gives AI models and coding agents desktop eyes
and hands through screen capture, mouse/keyboard injection, an MCP server, a floating HUD, voice,
and a resident daemon. BloodDrive is reimplementing that feature set in [Blood](https://github.com/anomalyco/blood)
with small C shims for the native desktop APIs.

> **Status:** this is a work in progress, not a complete or production-ready port. “Implemented”
> means source exists; it does not imply that the feature compiles in the current workspace,
> passes tests, works on hardware, or is ready for release. See [PARITY.md](PARITY.md) and
> [FEATURE_CHECKLIST.md](FEATURE_CHECKLIST.md) for the evidence and remaining gaps.

## Implemented areas

The following Blood modules and native shims exist. Their verification levels are recorded
separately in the progress documents; no area is currently marked production-ready.

| Area | Blood files / native shims | Important remaining work |
|---|---|---|
| Desktop backends | `desktop.blood`, `desktop_x11.blood`, `desktop_wayland.blood`, `desktop_fake.blood`; `blooddrive_x11.c`, `blooddrive_wayland.c`, `blooddrive_portal.c`, `blooddrive_hud.c` | Finish Wayland input, multi-monitor acceptance, and portal recovery |
| Configuration and privacy | `config.blood`, `credentials.blood`, `policy.blood` | Complete migration, unknown-key, and fail-closed policy review |
| CLI and dispatch | `cli.blood`, `main.blood`, `doctor.blood` | Re-run integration checks against the current workspace |
| Control engine | `control.blood`, `engine.blood` | Connect all execution paths and complete end-to-end acceptance |
| Models | `models.blood` | Finish role routing, streaming use, failover, and verification |
| MCP, daemon, and hosts | `mcp_server.blood`, `daemon.blood`, `host.blood`, `connect.blood` | Complete protocol parity, multi-client recovery, and live discovery |
| Audio and voice | `audio.blood`, `voice.blood` | Verify real STT/TTS devices and mid-task interruption |
| HUD, TUI, and i18n | `overlay.blood`, `tui.blood`, `i18n.blood` | Native rendering, interactive console, and visible Guide annotations remain |

## Build and check

Use a Blood toolchain compatible with `package.blood` and a C11 compiler. The native shims use
X11, Xtst, Xext, Wayland client, and D-Bus; GNOME portal capture also uses GStreamer with
`pipewiresrc` and `gst-launch-1.0`.

The integration lead can run the following commands. They were **not** run during this
documentation-only update:

```sh
blood check --all-errors
blood test
blood build blooddrive.main -o blooddrive
./blooddrive self-check
./blooddrive doctor
```

A successful build and test run is not hardware verification. Desktop, audio, and portal claims
must also be checked on the target machine.

## CLI

The task prompt is a **positional** argument, not `--prompt`:

```text
blooddrive run [PROMPT] [--text-only] [--transcript] [--headless] [--voice] [--task-kind run|plan|guide]
blooddrive plan [PROMPT] [shared task options]
blooddrive guide [PROMPT] [shared task options]
blooddrive mcp [--print-config] [--headless]
blooddrive self-check
blooddrive doctor [--auth] [--all-routes]
blooddrive config show
blooddrive config block-app <app>
blooddrive config private-app <app>
blooddrive config block-region <display> <x> <y> <width> <height>
blooddrive config migrate [--preview | --apply]
blooddrive provider list
blooddrive provider add <name> [provider fields]
blooddrive provider edit <name> [provider fields]
blooddrive provider remove <name>
blooddrive provider route <role> <provider>
blooddrive provider test <name>
blooddrive credential list
blooddrive credential set <name>
blooddrive credential remove <name>
blooddrive memory list
blooddrive memory add <entry>
blooddrive memory forget <index>
blooddrive memory edit
blooddrive memory reload
blooddrive connect <host>
blooddrive disconnect <host>
blooddrive daemon start
blooddrive daemon stop
blooddrive daemon status
blooddrive daemon logs
blooddrive usage
blooddrive history
blooddrive bench <output>
blooddrive session stop
blooddrive stop
```

For example:

```sh
blooddrive run "Describe the active window" --text-only
```

## Offline voice setup

The production voice path uses a project-owned virtual environment so Ubuntu's externally managed
system Python is not modified. The verified installation is:

```sh
python3 -m venv ~/.local/share/blooddrive/voice-venv
~/.local/share/blooddrive/voice-venv/bin/pip install -r requirements-voice.txt
mkdir -p ~/.local/share/blooddrive/models
curl -fL -o ~/.local/share/blooddrive/models/en_US-lessac-medium.onnx \
  https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/lessac/medium/en_US-lessac-medium.onnx
curl -fL -o ~/.local/share/blooddrive/models/en_US-lessac-medium.onnx.json \
  https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/lessac/medium/en_US-lessac-medium.onnx.json
~/.local/share/blooddrive/voice-venv/bin/python -c "from faster_whisper import WhisperModel; WhisperModel('small.en', device='cpu', compute_type='int8')"
```

`requirements-voice.txt` pins `av==15.1.0`; newer `av` releases are incompatible with the installed
faster-whisper driver. The default Piper model and faster-whisper `small.en` CPU INT8 model are
resident locally. A real Piper → faster-whisper round trip produced `Hello Blood Drive` during
verification. Microphone/speaker and mid-task interruption still require device-level acceptance.

## Current GNOME portal blocker

GNOME's `xdg-desktop-portal-gnome` inhibits new RemoteDesktop sessions while earlier sessions
are still live. BloodDrive has process-exit cleanup that closes the portal session, but repeated
session creation, portal denial/closure, and reconnect behavior still require hardware testing.

The authorized PipeWire descriptor and three-stream capture worked in one historical live run
**before the region refactor**. Region-origin capture, cropping/compositing, and pointer-stream
selection are implemented, but **the region refactor is not live-verified**. Per-monitor input
acceptance is also unverified. Do not treat the earlier full-desktop capture result as acceptance
of the current region code.

## License and attribution

BloodDrive retains DeskDive's **MIT OR Apache-2.0** license; you may choose either license.
See [LICENSE-MIT](LICENSE-MIT), [LICENSE-APACHE](LICENSE-APACHE), and the attribution and
modification notices in [NOTICE](NOTICE).

## Provenance

This is a derivative Blood port of DeskDive v0.5.2 by lymvista and the DeskDive contributors.
The original's desktop-backend/driver separation, role-based model routing, file-based control
plane, and observation capture inform the port. Blood services replace Rust traits, and typed
effects replace Rust error plumbing. Blood is still pre-alpha; compatibility, crypto, and TLS
should be reviewed before production use.
