# BloodDrive quickstart tutorial

BloodDrive is a Linux desktop-control agent with a floating HUD, offline voice tools, a resident
daemon, and an MCP server for OpenCode/Basalt/Claude Code. It is still a work in progress; use the
verification notes in [HANDOFF.md](HANDOFF.md) before treating it as production ready.

Local milestone `5634284` passes **685/685** Blood tests, compiler checks, lint, and release
installation. It shares one AT-SPI observation snapshot with a 100 ms discovery budget, reuses dynamic MCP response buffers, compacts expired delivered observations, coalesces portal leases, and adds row-copy and native zlib PNG fast paths. The on-demand daemon owns one combined GNOME portal session for capture and input;
probes do not trigger consent, and idle/Emergency Stop closes it while preserving the atomic private
restore token. Each dispatcher reuses one resident MCP child and forwards modern `server/discover`
negotiation. Unlocked GNOME passed sequential/concurrent MCP reuse, a real OpenCode/Basalt task,
and genuine HUD approval of a mixed-scale drag. A complete final benchmark has not finished;
the partial report is not acceptance evidence. Native ASan is environment-blocked by the
missing `libclang_rt.asan` runtime. Physical speaker, voice recovery, HUD exclusion, recording, and
extended stability remain hardware-pending. Basalt stays running with `mistral` and the
**1,048,576-token** context; OpenCode’s lightweight dispatcher and REA configuration are preserved.

## 1. Install build requirements

Use a C11 compiler, `pkg-config`, and the native development packages for X11, Xtst, Xext,
Wayland-client, D-Bus, and libdrm. On Debian/Ubuntu:

```sh
sudo apt-get update
sudo apt-get install -y build-essential pkg-config \
  libx11-dev libxrandr-dev libxtst-dev libxext-dev libwayland-dev libdbus-1-dev libdrm-dev
```

Install Blood **0.0.28**, which is the version pinned by `package.blood`:

```sh
curl -fsSL https://blood-lang.org/install.sh | sh -s -- --version 0.0.28
export PATH="$HOME/.blood/bin:$PATH"
blood --version
```

GNOME portal capture additionally uses PipeWire and GStreamer's PipeWire plugin. The installer
reports optional GNOME and offline-voice tools without preventing installation of a prebuilt binary.

## 2. Build and install

From this repository:

```sh
blood check --all-errors
BLOOD_NO_VERDICT_CACHE=1 blood test
blood lint
blood build blooddrive.main --release -o blooddrive
./install.sh install
```

Or let the installer run the same checks and build for you:

```sh
./install.sh install --build
```

The installer writes the executable to `$HOME/.local/bin/blooddrive`, installs the user systemd
unit and desktop launcher, and backs up the existing BloodDrive configuration before changing it.
Configuration, credentials, memory, voice models, and portal restore state are preserved. Installation
and upgrades leave `blooddrive.service` **disabled and inactive** by default. To deliberately enable
the optional resident service, run `./install.sh install --enable-service` or
`systemctl --user enable --now blooddrive.service`.

## 3. Open the floating controller

```sh
blooddrive hud
```

The pill supports dragging, microphone input, pause/resume, and Stop. Expand it for the 11-tab
control panel. The private SNI/DBusMenu tray provides Activate, Show, Hide, and Quit; native Wayland
presentation is used as a fallback when X11 is unavailable. The expanded prompt editor takes keyboard
focus; other panel content remains click-through. Use **Ctrl+Alt+S** for the global emergency stop.
Stop exits the HUD and stops the user service; it does not stop the Basalt inference server.

## 4. Run a desktop task

A positional prompt is required; `--prompt` is not used:

```sh
blooddrive run --text-only "Open Steam and show me the profile page"
blooddrive plan --text-only "Inspect the current editor without changing anything"
blooddrive guide --text-only "Explain what I should click next"
```

Sensitive actions require genuine local confirmation. Plan and Guide record proposed actions
without applying them. Use `blooddrive stop` or the HUD Stop button to interrupt active work.

## 5. Connect an MCP client

Print an OpenCode-compatible server snippet:

```sh
blooddrive mcp --print-config
```

For OpenCode, use the lightweight dispatcher:

```sh
blooddrive mcp-dispatch
```

It discovers the same 21-tool catalog without starting the full application. Each actual desktop
`tools/call` starts one full `blooddrive mcp` server, serializes the call, and closes that server
afterward. Direct stdio clients that want a persistent full server can still run `blooddrive mcp`.
The server exposes desktop capture, pointer, keyboard, window, URL, session, annotation, resident
Watch lifecycle (`watch_start`, `watch_stop`, `watch_status`), and semantic AT-SPI button actions.
Existing normalized MCP actions remain available, including action/update/workflow unions and
checkpoint/review receipts. AT-SPI discovery is time-bounded; an unavailable accessibility bus is
reported honestly rather than delaying observation for the full D-Bus timeout. Sensitive mutations
still pass through the same policy and confirmation engine as CLI and HUD actions.

## 6. Use offline voice

Install the voice environment and models using the project's voice setup instructions, then run:

```sh
export PATH="$HOME/.local/share/blooddrive/voice-venv/bin:$PATH"
blooddrive run --voice --transcript
```

Speak a task, or say `stop`, `quit`, or `exit` to end the session. Conversation history is retained
across turns, and playback uses a persistent ALSA process where supported. Set `BLOODDRIVE_DATA` to
override the profile data directory; otherwise XDG data home and HOME are used for models and the
offline virtual environment. `[voice_output]` settings select the loopback TTS endpoint, model, voice,
24 kHz PCM rate, sentence streaming, and optional environment/credential key references. Wake-word
and emergency transcription paths enforce local-only inference. Physical microphone, speaker quality,
reconnects, and spoken barge-in still require hardware acceptance.

## 7. Configure providers without losing Basalt

The active profile uses Basalt at `http://127.0.0.1:8081/v1` with the discovered `mistral` model.
You can add an optional Ollama provider without changing that route:

```sh
blooddrive provider add ollama-local --kind ollama --model qwen3.5:2b
blooddrive provider models ollama-local
blooddrive provider test ollama-local
```

Use `blooddrive provider route <role> <provider>` only when you intentionally want to switch a role.
Model downloads are never implicit; select and test a provider before routing work to it.

## 8. Review and troubleshooting

- `blooddrive doctor` checks desktop capture, audio tools, and model configuration.
- `blooddrive self-check` performs a local desktop/capture smoke check.
- `blooddrive session status` shows the active session state.
- `systemctl --user is-enabled blooddrive.service` and `systemctl --user is-active blooddrive.service`
  report `disabled` and `inactive` when BloodDrive is fully closed.
- `journalctl --user -u blooddrive.service -b` shows daemon logs.

The integrated 0.0.28 candidate passed `blood check --all-errors`, **601/601** uncached tests, and
**0 lint findings**. The release binary was installed with matching source/installed SHA-256
`a0822437f45a0ff0191df1cb67fbdfd1fc0b2df63dd0250b08e4491cf841504b`. Earlier unlocked self-check
captured **1920x1080**; the final locked run failed capture after three attempts, and the lock was not
toggled. Native C/event, Xvfb, and installer checks pass. Real resident ListeningStart/Stop and
OpenCode/REA connections also passed. The eight-hour supervised daemon soak completed **480/480** samples with RSS fixed at **9,612 KiB**
and FD count fixed at **6**, with no daemon exit or orphan worker. Hardware-specific acceptance and
production-readiness claims remain pending; see [HANDOFF.md](HANDOFF.md) for the complete evidence and
remaining blockers.
