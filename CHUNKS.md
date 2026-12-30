# BloodDrive chunk tracker

Updated 2026-12-30 by the integration lead. Status levels: 0 missing, 1 designed, 2 implemented, 3 compiles, 4 unit tested, 5 integration tested, 6 hardware verified, 7 production ready. A passing mock test is not hardware verification.

| Chunk | Scope | Status | Dependencies / remaining issues | Verification |
|---|---|---:|---|---|
| 01 | Emergency stop and cancellation | 4 | Shared stop integration across CLI/MCP/voice/daemon remains; live latency unverified | 327 project tests pass; control regressions pass |
| 02 | Unified desktop permission engine | 4 | Allow-list schema and daemon target checks need final review | Plan/Guide/app/region/MCP tests pass |
| 03 | Privacy and local confirmation | 4 | Genuine local console approval wired; hardware dialog verification pending | Confirmation and privacy regressions pass |
| 04 | Configuration and data preservation | 4 | Unknown-key warning and live CLI round-trip remain | 7 config tests plus full suite pass |
| 05 | GNOME Wayland screen capture | 5 | Native portal descriptor fix works in one live run; reconnect and per-monitor acceptance remain | Real 3-stream frames consumed; full-desktop PNGs 7680x2560, non-black and changing |
| 06 | Multi-monitor and input control | 2 | Click/move/drag/scroll/type verification on all three monitors remains | Monitor enumeration only; no input acceptance yet |
| 07 | Window intelligence and semantic control | 1 | AT-SPI tree, OCR, aliases and semantic discovery not integrated | No hardware verification |
| 08 | Action execution and verification | 2 | Connect control engine to production loop; receipts and stale-observation refusal remain | Bounded-turn tests in progress |
| 09 | Screenshot and vision optimization | 1 | Apply vision_max_edge in the actual outgoing request | No production measurement yet |
| 10 | Basalt and local model integration | 2 | Role routing, streaming, failover and verification remain | Existing Basalt smoke tests only |
| 11 | Advanced model providers | 1 | Responses, Anthropic, Gemini and realtime adapters remain | No live provider verification |
| 12 | Real local speech recognition | 4 | Resident faster-whisper/whisper.cpp and service fallback implemented; real microphone verification pending | Voice/audio mock and process tests pass |
| 13 | Real local text-to-speech | 4 | Resident Piper/Kokoro/Flite fallback and 20 ms cancellation implemented; speaker verification pending | Voice tests pass |
| 14 | Natural conversational voice | 4 | Shared playback gate, PTT dictation and concurrent stop watcher wired; live conversation pending | 327 project tests pass; no hardware verification |
| 15 | Production daemon and IPC | 4 | Unix-socket auth/multiple clients implemented; forced-crash recovery test pending | Daemon/IPC regressions pass |
| 16 | Complete MCP feature parity | 4 | Shared engine mutations and stdout fix implemented; full upstream field audit pending | MCP tests and real capture round-trip pass |
| 17 | OpenCode and coding-agent integration | 4 | Backup/preservation implemented; live OpenCode discovery pending | Connect regression tests pass |
| 18 | Foreground agents and automation | 1 | Agent launch, supervision and context handoff remain | Not integration tested |
| 19 | Native floating HUD and tray | 1 | Native rendering and tray remain | Existing layout only |
| 20 | Guide mode and annotations | 1 | Visible annotation rendering remains | No hardware verification |
| 21 | Interactive terminal UI and settings | 1 | Interactive console, setup and all translations remain | Static frame only |
| 22 | Session events, memory and telemetry | 1 | Event streaming, pricing and retention remain | Partial scaffolding |
| 23 | Recording, screenshots and surfaces | 1 | Opt-in recording/export/history remain | Recording disabled by default |
| 24 | Performance and resource optimization | 1 | Measure after functional integration | Earlier capture measurements are stale |
| 25 | Reliability and error recovery | 1 | Portal/audio/model/daemon failure recovery remains | Portal session retirement added |
| 26 | Installation, packaging and documentation | 4 | MIT/Apache notices and README/parity corrections added; release packaging remains | License comparisons and doc checks pass |
| 27 | Cross-platform parity | 1 | Linux first; Windows/macOS later | Not hardware verified |
| 28 | End-to-end acceptance testing | 0 | Run after chunks 01-27 are integrated | Not started |

## Active workstreams

- Control/cancellation/permissions: `control.blood`, `engine.blood`, `policy.blood` and their tests.
- Configuration preservation: `config.blood`, `config_tests.blood`.
- Voice/audio: `voice.blood`, `audio.blood` and their tests.
- Daemon/MCP/OpenCode: `daemon.blood`, `mcp_server.blood`, `connect.blood` and their tests.
- Integration lead: portal capture, shared interfaces, builds, commits and documentation.

## Verification log

- `0a69199`: portal/input/takeover/black-frame refusal committed locally; not pushed.
- Restore-token file persistence implemented with user-only mode `0600`; live token file created and rewritten.
- Authorized `OpenPipeWireRemote` fd is retained and passed to `pipewiresrc fd=0`; `target-object=<pipewire-serial>` is parsed from each stream. Portal handle tokens are process/sequence-unique.
- Capture now accepts a desktop origin, crops per-monitor regions, skips non-intersecting streams, and selects the motion stream under the pointer.
- Live `self-check` (before the region refactor): three portal streams consumed 8,294,400 / 21,233,664 / 14,745,600 bytes; `capture: ok`.
- Two real MCP `screen_capture` calls returned 7680x2560 PNGs with non-black content and different frame hashes.
- Full `blood check --all-errors` and `blood test` are pending final integration of the parallel workstreams.
