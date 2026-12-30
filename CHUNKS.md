# BloodDrive chunk tracker

Updated 2026-12-30 by the integration lead. Status levels: 0 missing, 1 designed, 2 implemented, 3 compiles, 4 unit tested, 5 integration tested, 6 hardware verified, 7 production ready. A passing mock test is not hardware verification.

| Chunk | Scope | Status | Dependencies / remaining issues | Verification |
|---|---|---:|---|---|
| 01 | Emergency stop and cancellation | 4 | Shared stop integration across CLI/MCP/voice/daemon remains; live latency unverified | 327 project tests pass; control regressions pass |
| 02 | Unified desktop permission engine | 4 | Allow-list schema and daemon target checks need final review | Plan/Guide/app/region/MCP tests pass |
| 03 | Privacy and local confirmation | 4 | Genuine local console approval wired; hardware dialog verification pending | Confirmation and privacy regressions pass |
| 04 | Configuration and data preservation | 4 | Unknown-key warning and live CLI round-trip remain | 7 config tests plus full suite pass |
| 05 | GNOME Wayland screen capture | 5 | Native portal descriptor fix works in one live run; reconnect and per-monitor acceptance remain | Real 3-stream frames consumed; full-desktop PNGs 7680x2560, non-black and changing |
| 06 | Multi-monitor and input control | 4 | Fractional XTEST coordinate mapping implemented and pointer placement verified on DP-4; application-level click/type acceptance remains blocked by editor focus | Two physical monitors verified; third-monitor coverage remains synthetic |
| 07 | Window intelligence and semantic control | 4 | Native AT-SPI tree/focus implemented; OCR, aliases and semantic discovery integration remain | AT-SPI parser/tests pass; live semantic acceptance pending |
| 08 | Action execution and verification | 4 | Bounded workflows, lineage, receipts and post-action verification implemented; full editor-task acceptance remains | 400 project tests pass; Basalt plan smoke test passes |
| 09 | Screenshot and vision optimization | 4 | vision_max_edge is applied in outgoing model requests; production latency/coordinate acceptance remains | Model resize tests pass |
| 10 | Basalt and local model integration | 4 | Role routing, failover, streaming and metered usage implemented; live multi-role task remains | Basalt plan smoke test and model tests pass |
| 11 | Advanced model providers | 4 | Responses, Anthropic, Gemini and realtime codecs implemented; realtime WebSocket transport remains | Adapter tests pass |
| 12 | Real local speech recognition | 4 | Resident faster-whisper/whisper.cpp and service fallback implemented; real microphone verification pending | Voice/audio mock and process tests pass |
| 13 | Real local text-to-speech | 4 | Resident Piper/Kokoro/Flite fallback and 20 ms cancellation implemented; speaker verification pending | Voice tests pass |
| 14 | Natural conversational voice | 4 | Shared playback gate, PTT dictation and concurrent stop watcher wired; live conversation pending | 327 project tests pass; no hardware verification |
| 15 | Production daemon and IPC | 4 | Authenticated Unix sockets, multiple clients and recovery implemented; forced-crash acceptance remains | Daemon/IPC regressions pass |
| 16 | Complete MCP feature parity | 4 | Shared engine mutations and JSON-RPC-only stdout implemented; full field audit remains | 14 tools discovered; MCP tests pass |
| 17 | OpenCode and coding-agent integration | 5 | Backup/preservation and live registration verified; remaining host presets need CLI wiring | opencode mcp list shows blooddrive and rea; move_cursor/screen_capture called |
| 18 | Foreground agents and automation | 4 | ACP/Codex/custom presets, supervision and handoff implemented; CLI selection integration remains | 12 host tests and live ACP test pass |
| 19 | Native floating HUD and tray | 5 | X11/XWayland HUD window presented and hidden correctly; tray and native wl_surface remain | Real Basalt plan showed BloodDrive HUD window |
| 20 | Guide mode and visual annotations | 4 | Annotation rasterization and Guide rendering implemented; native annotation acceptance remains | Overlay tests pass; draw mocks only |
| 21 | Interactive terminal UI and settings | 5 | Retained interactive console and 453-key/nine-locale catalogs implemented; settings persistence remains | UI tests pass; interactive smoke test pending |
| 22 | Session events, memory and telemetry | 4 | Structural JSONL events, cursors, metrics and redacted memory implemented; production emission audit remains | Event/telemetry tests pass |
| 23 | Recording, screenshots and surfaces | 4 | Explicit recording, ffmpeg encoding, exports and history implemented; live recording acceptance remains | Recording/export tests pass |
| 24 | Performance and resource optimization | 1 | Measure after functional integration | Earlier capture measurements are stale |
| 25 | Reliability and error recovery | 2 | Portal cleanup/retry, fail-closed capture and agent recovery implemented; sustained failure testing remains | Portal and ACP recovery tests pass |
| 26 | Installation, packaging and documentation | 4 | MIT/Apache notices, voice setup and parity docs added; release packaging remains | License comparisons and doc checks pass |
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
- Final integrated verification: `blood check --all-errors` passes; uncached `blood test` passes 400/400; release build succeeds.
- Native X11/XWayland HUD window was observed during a real Basalt plan and hidden on exit.
- OpenCode 2.7.0 shows both `blooddrive` and `rea` connected; `move_cursor` and `screen_capture` were called through OpenCode.
- Offline voice installation verified with a real Piper synthesis and faster-whisper transcription (`Hello Blood Drive`).
- `blooddrive ui` first-run and normal retained consoles both accepted scripted `q` and exited 0.
- Explicit X11 recording captured one frame and produced a valid MP4 (`ffprobe` duration 0.5 s); raw paths now work across CLI processes.
- Isolated install/uninstall and real systemd user start/status/stop all passed; configuration and voice models were preserved.
- X11 capture benchmark: 20 samples, median 788.4 ms, mean 790.8 ms. Daemon idle measured 0% CPU and 8.8 MiB RSS; SIGKILL restart and graceful stop passed.
- Current GNOME portal inhibition remains a hardware blocker; region-origin capture and per-monitor input are not claimed live-verified. Fractional XTEST mapping was verified by pointer placement on DP-4, but editor text acceptance remains unverified.
