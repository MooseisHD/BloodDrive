# BloodDrive — agent guidance

This is a Blood package (`package.blood` + `.blood` files): the full port of DeskDive
(lymvista, Rust) to Blood. Run `blood guide` for syntax/laws, `blood guide std` for typed stdlib
signatures, and `blood guide list` for all topics. Run `blood check` and `blood test` after edits
(both auto-sync disk).

Project docs, in order of importance:

1. `ARCHITECTURE.md` — Blood syntax cheat sheet (obey it exactly), frozen shared modules,
   wave-1 workstream contracts.
2. `WAVE2.md` — wave-2 workstream contracts (overlay, tui, daemon/host, wayland, i18n).
3. `FEATURE_CHECKLIST.md` — module-by-module map from the Rust tree to Blood files, with status.

Reference sources:

- Rust original (read it before porting a module): `/tmp/opencode/blooddrive`
- Blood std + package docs: `/tmp/opencode/blood` (`pkg/<name>/README.md` per package)

Rules for workstream agents:

- Own ONLY the files your contract lists; never edit shared/lead files (`package.blood`,
  `main.blood`, `cli.blood`, `doctor.blood`, `config.blood`, `credentials.blood`,
  `desktop*.blood`, `ARCHITECTURE.md`, `FEATURE_CHECKLIST.md`).
- If you need a new dependency or a shared-type change, code around it and report the need to the
  lead in your final message.
- Verify with `blood check --all-errors` + `blood test` before finishing; fix every diagnostic
  pointing at your files. Ignore diagnostics in files you don't own (other agents are mid-write).
  If the shared store conflicts, retry with `--db /tmp/opencode/dd-<yourname>.db`.
- Do not run `blood build` (the lead does integration builds).
- Sibling namespaces need full qualification: from `blooddrive.control` write
  `blooddrive.desktop.Rect`, not `desktop.Rect`.
