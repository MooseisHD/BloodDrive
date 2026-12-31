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

## Current verification snapshot

Local milestone `5634284` adds a shared AT-SPI observation snapshot with a 100 ms discovery budget, reusable dynamic MCP response buffers, TTL-based delivered-observation compaction, coalesced portal leases, row-copy composition fast paths, and a native zlib PNG encoder with Sub/Up filtering.

Local milestone `5634284` passes `blood check --all-errors`, **685/685** uncached project tests, and
`blood lint` with **0 findings**. The release binary at `/home/gumbyj/.local/bin/blooddrive` matches
the source SHA-256 `fa403439b577ba7dbb6811094b84d3478b7f3258007e85a917c8884a347a5730`.
The on-demand daemon now owns one combined GNOME portal session for capture and input; each
dispatcher reuses one resident MCP child and forwards modern `server/discover` negotiation.
Capability, discovery, status, and diagnostics probes do not trigger consent. Leases, atomic private restore-token
rotation, denial latching, stop-file cancellation, and idle/Emergency Stop cleanup are implemented.

Unlocked GNOME verification passed three-stream capture, sequential and concurrent dispatcher reuse,
and idle shutdown. A real OpenCode/Basalt task completed `desktop_observe` and `move_cursor`. Genuine
HUD approval completed a destructive drag with the correct mixed-scale DP-3 endpoint `(3072,2724)`;
an unapproved timeout failed closed. A complete final benchmark has not finished; the partial
report is not acceptance evidence.

`blooddrive.service` remains disabled/inactive. OpenCode's `mcp-dispatch`/`pool=false` registration,
REA, and Basalt `mistral` with the **1,048,576-token** context are preserved. Native ASan is currently
environment-blocked by the missing `libclang_rt.asan` runtime. Physical speaker, voice
interruption/recovery, native HUD exclusion, recording, and extended stability remain open. BloodDrive
is not yet production ready. See [HANDOFF.md](HANDOFF.md) for the complete evidence and blockers.

The following native/integration results were also recorded in the verification log:

- A real Basalt plan presented and hid the native X11/XWayland BloodDrive HUD window.
- OpenCode 2.7.0 showed both `blooddrive` and `rea` connected; `move_cursor` and
  `screen_capture` were called through OpenCode.
- Offline voice produced a real Piper synthesis and faster-whisper transcription of
  `Hello Blood Drive`.

**Remaining hardware acceptance is still open.** Unlocked GNOME capture and the shared portal owner
are verified, but independent drags on every scaled/rotated monitor, region-origin edge cases, native
HUD capture exclusion, physical speaker output, microphone/speaker reconnect, and mid-task voice
interruption still require verification. No BloodDrive subsystem is marked production ready.

## Implemented areas

The following Blood modules and native shims exist. Their verification levels are recorded
separately in the progress documents; no area is currently marked production-ready.

| Area | Blood files / native shims | Important remaining work |
|---|---|---|
| Desktop backends | `desktop.blood`, `desktop_x11.blood`, `desktop_wayland.blood`, `desktop_fake.blood`; `blooddrive_x11.c`, `blooddrive_wayland.c`, `blooddrive_portal.c`, `blooddrive_hud.c` | Finish Wayland input, multi-monitor acceptance, and portal recovery |
| Configuration and privacy | `config.blood`, `credentials.blood`, `policy.blood` | Complete migration, unknown-key, and fail-closed policy review |
| CLI and dispatch | `cli.blood`, `main.blood`, `doctor.blood` | Re-run integration checks against the current workspace |
| Control engine | `control.blood`, `engine.blood`, `host.blood`, `watch.blood` | Physical evdev takeover, condition-driven Watch, ACP cancellation, and production agent supervision are implemented; complete native HUD propagation and end-to-end acceptance |
| Models | `models.blood` | Basalt routes and Ollama NDJSON streaming/retry/failover are implemented; complete live provider and incremental-stream acceptance |
| MCP, daemon, and hosts | `mcp_server.blood`, `daemon.blood`, `host.blood`, `connect.blood` | Action/update/workflow unions, modern state handles, observation receipts, and production agent supervision are implemented; finish remaining semantic/host protocol and sustained multi-client recovery |
| Audio and voice | `audio.blood`, `voice.blood` | Offline wake enforcement, streaming STT/TTS, voice-output settings, and resident cancellation are implemented; verify physical microphone/speaker reconnect and barge-in |
| HUD, TUI, and i18n | `overlay.blood`, `tui.blood`, `i18n.blood` | X11 HUD, private SNI/DBusMenu tray, and native Wayland overlay are integrated; target-monitor visuals, capture exclusion, and full interactive acceptance remain |
| Installation and packaging | `install.sh`, `blooddrive.service`, release commands below | Review packaged dependencies, notices, and end-to-end acceptance |

## Build, check, and release

`package.blood` pins Blood **0.0.28**. Use that toolchain (or a newer compatible release after
running the bundled migration) and a C11 compiler. The native shims use
X11, Xtst, Xext, Wayland client, and D-Bus; GNOME portal capture also uses GStreamer with
`pipewiresrc` and `gst-launch-1.0`.

On Debian/Ubuntu, the native build dependencies are provided by `pkg-config`, a C compiler,
`libx11-dev`, `libxrandr-dev`, `libxtst-dev`, `libxext-dev`, `libwayland-dev`, `libdbus-1-dev`, and `libdrm-dev`. GNOME runtime
also needs `xdg-desktop-portal-gnome`, PipeWire, and the GStreamer PipeWire plugin
(`gstreamer1.0-pipewire` on Ubuntu). These optional runtime tools are reported by the installer;
they are not required merely to install an already-built binary.

The integration lead can run the following commands. A successful build and test run is not
hardware verification:

```sh
blood update --check || test $? -eq 1
blood check --all-errors
BLOOD_NO_VERDICT_CACHE=1 blood test
blood lint
blood build blooddrive.main --release -o blooddrive
./blooddrive self-check
./blooddrive doctor
```

The installer exposes the same release workflow as `./install.sh check` and
`./install.sh build`. `install --build` runs check, test, and the release build before installing.
Do not confuse the release build with the development binary used for iteration. When a newer
Blood release is available, update the compiler, then run `BLOOD_TOOLCHAIN=local blood pkg update`
and `BLOOD_TOOLCHAIN=<version> blood rewrite --to <version> --from 0.0.28`, and rerun all checks
before installing. A recurring
update check keeps this project from silently remaining on an old compiler; updates are still
validated locally and are not pushed to GitHub without approval. OpenCode automation
`aut_2c8ffcc64001JwkPNnFk6YMuBz` runs this check daily at 09:00 UTC.

## Quickstart tutorial

New to BloodDrive? Follow the [quickstart tutorial](TUTORIAL.md) for installation, the floating HUD,
desktop tasks, MCP setup, offline voice, optional Ollama providers, and troubleshooting. The tutorial
also includes the current verification limitations so you do not mistake a source milestone for a
production-ready release.

## Floating controller and application launcher

Run `blooddrive hud` to open the on-demand floating PC-control pill. It provides microphone,
pause/resume, emergency stop, dragging, and an expanded 11-tab control panel. The pill is draggable
from any surface and restores its dropped monitor on restart. The private SNI/DBusMenu tray provides
Activate, Show, Hide, and Quit, with native Wayland presentation as a fallback. The expanded panel
keeps other content click-through and preserves the previous application's keyboard focus.

The installer adds `blooddrive.desktop` and `blooddrive.svg` under the user's XDG applications and
icon directories. The desktop entry executes the installed binary as `blooddrive hud`, so the
application menu opens the floating controller directly. `blooddrive ui` remains the terminal
console. `blooddrive mcp` exposes the full PC-control server, while OpenCode uses the lightweight
`blooddrive mcp-dispatch` catalog/dispatcher and starts the full server only for desktop tool calls.

## User installation and removal

From the source directory, with a release `blooddrive` binary already present:

```sh
./install.sh install
# Or build and check first:
./install.sh install --build
```

The default user-level destinations are:

- binary: `$HOME/.local/bin/blooddrive` (or `$PREFIX/bin/blooddrive`);
- service: `${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user/blooddrive.service`;
- configuration: `${XDG_CONFIG_HOME:-$HOME/.config}/blooddrive`;
- data and voice models: `${XDG_DATA_HOME:-$HOME/.local/share}/blooddrive`;
- desktop launcher: `${XDG_DATA_HOME:-$HOME/.local/share}/applications/blooddrive.desktop`;
- application icon: `${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor/scalable/apps/blooddrive.svg`.

`BLOODDRIVE_BIN_DIR`, `BLOODDRIVE_SERVICE_DIR`, `BLOODDRIVE_DESKTOP_DIR`, and `BLOODDRIVE_ICON_DIR`
can override the install destinations.
The installer copies files through temporary files and renames them into place. Before installing
files, it copies the complete existing BloodDrive config directory, including settings,
`env`, `credentials`, memory, and the portal restore token, to a user-only directory under
`${XDG_CONFIG_HOME:-$HOME/.config}/backups/blooddrive/`. It does not overwrite the active config.

The installer detects missing Blood, compiler, `pkg-config`, and native development dependencies
when building. GNOME and offline-voice tools are optional runtime dependencies and produce
warnings rather than blocking a prebuilt installation. If `systemctl --user` is available, the
installer reloads the user manager and leaves the service **disabled and inactive** by default.
Installation and upgrades never enable or start BloodDrive automatically. To deliberately choose the
optional resident service, use `./install.sh install --enable-service` or enable it manually:

```sh
systemctl --user disable --now blooddrive.service
systemctl --user daemon-reload
# Expected: disabled / inactive
```

Enable and start it explicitly when needed:

```sh
systemctl --user daemon-reload
systemctl --user enable --now blooddrive.service
systemctl --user status blooddrive.service
journalctl --user -u blooddrive.service -b
```

The unit runs the foreground daemon with `blooddrive daemon run`. Use `blooddrive daemon stop`
for the file/IPC control plane, or `systemctl --user stop blooddrive.service` for the service.

Remove only the installed binary, unit, desktop launcher, and icon:

```sh
./install.sh uninstall
# Or leave systemd untouched:
./install.sh uninstall --no-systemd
```

Uninstall preserves the configuration, credentials, backups, data, and downloaded voice models.
It does not remove the source tree or the release binary in the repository.

## CLI

The task prompt is a **positional** argument, not `--prompt`:

```text
blooddrive run [PROMPT] [--text-only] [--transcript] [--headless] [--voice] [--task-kind run|plan|guide]
blooddrive plan [PROMPT] [shared task options]
blooddrive guide [PROMPT] [shared task options]
blooddrive mcp [--print-config] [--headless]
blooddrive self-check
blooddrive doctor [--auth] [--all-routes] [--list-microphones] [--test-microphone ID]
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
blooddrive daemon run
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
system Python is not modified. The first setup needs network access to install Python packages and
download models; subsequent synthesis and transcription are local and do not require a model API.

```sh
export BLOODDRIVE_DATA="${XDG_DATA_HOME:-$HOME/.local/share}/blooddrive"
export VOICE_VENV="$BLOODDRIVE_DATA/voice-venv"
export PATH="$VOICE_VENV/bin:$HOME/.local/bin:$PATH"

python3 -m venv "$VOICE_VENV"
"$VOICE_VENV/bin/python" -m pip install -r requirements-voice.txt
mkdir -p "$BLOODDRIVE_DATA/models"
curl -fL --retry 3 -o "$BLOODDRIVE_DATA/models/en_US-lessac-medium.onnx" \
  https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/lessac/medium/en_US-lessac-medium.onnx
curl -fL --retry 3 -o "$BLOODDRIVE_DATA/models/en_US-lessac-medium.onnx.json" \
  https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/lessac/medium/en_US-lessac-medium.onnx.json
"$VOICE_VENV/bin/python" -c "from faster_whisper import WhisperModel; WhisperModel('small.en', device='cpu', compute_type='int8')"
```

`requirements-voice.txt` pins `av==15.1.0`; newer `av` releases are incompatible with the installed
faster-whisper driver. The default Piper model and faster-whisper `small.en` CPU INT8 model are
resident locally after the downloads. A real Piper → faster-whisper round trip produced
`Hello Blood Drive` during verification. Microphone/speaker and mid-task interruption still require
device-level acceptance.

Voice runtime paths are profile-aware: set `BLOODDRIVE_DATA` to override the data directory, or use
`XDG_DATA_HOME`/`HOME` normally. Relative Piper model paths resolve under that directory's `models/`
folder, and the offline virtual environment is looked up under `voice-venv/`. An absolute
`piper_model` in `[control]` remains supported for a custom model location; no cloud inference is
selected implicitly.

The service adds the voice virtual environment to `PATH`. For a foreground shell, export the same
`PATH` shown above.

### Offline voice troubleshooting

- On Ubuntu, install `python3-venv` and `python3-pip` if `python3 -m venv` or `pip` is unavailable.
- Keep the pinned `av` version and reinstall with the virtual environment's own `python -m pip`.
- Check that both Piper `.onnx` files and the faster-whisper `small.en` cache are present before
  going offline. A missing model is a setup issue, not a network-provider failure.
- Run `piper --help` and the faster-whisper import command above to distinguish a missing executable
  from a missing model or audio device.
- Use `blooddrive doctor --list-microphones` and `blooddrive doctor --test-microphone <id>` for
  microphone diagnostics. Test speaker output separately; a successful synthesis does not prove
  that a physical speaker or microphone is accepted.
- EchoSTT/EchoTTS are test stand-ins, not speech recognition or synthesis.

## GNOME portal troubleshooting

GNOME's `xdg-desktop-portal-gnome` inhibits new RemoteDesktop sessions while earlier sessions
are still live. BloodDrive's on-demand daemon owns one combined session and closes it on idle or
Emergency Stop; other processes forward through authenticated IPC instead of creating competing
sessions. Restore-token rotation is atomic and private. Denial/closure and reconnect behavior still
require hardware testing.

If capture or input fails:

1. Run `blooddrive self-check` and `blooddrive doctor`; inspect
   `journalctl --user -u blooddrive.service -b` and `blooddrive daemon logs`.
2. Confirm that `xdg-desktop-portal-gnome`, PipeWire, `gst-launch-1.0`, and the PipeWire GStreamer
   plugin are installed and running. Accept the portal permission dialog and select the desired
   monitors.
3. Stop the on-demand daemon with `blooddrive daemon stop` and retry an explicit capture. Idle and
   Emergency Stop close the shared session; the next explicit request restores authorization.
4. Test full-desktop and each monitor region separately, including negative origins, gaps between
   monitors, and scaled or rotated displays. Mixed-scale pointer mapping is implemented, but remaining
   region edge cases still need hardware verification.
5. Exercise clicks, movement, dragging, scrolling, and typing independently on every monitor. The
   DP-3 mixed-scale drag is verified; the other monitors remain acceptance-pending.

A black frame or failed portal session is not evidence that the region refactor works. The earlier
three-stream, 7680x2560 full-desktop captures predate that refactor and are not acceptance evidence
for current region capture.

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
