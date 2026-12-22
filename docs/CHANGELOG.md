# Changelog

All notable changes to Rasat Agent are recorded here. This project follows
[Semantic Versioning](https://semver.org/).

## 0.1.2-beta — 2026-12-22

### Added
- GUI `/resume` (`/devam`): list saved sessions and reopen one by number or id directly
  from the window composer, sharing the same session-archive restore path as the sidebar
  and safely rejecting resume requests while an agent turn is running.

### Fixed
- Test suite reliability under parallel load: `test_memory` now measures CPU time instead
  of wall-clock latency, and `test_terminal` isolates temporary copies while preserving
  the 20,000-line large-output pipe stress test.

## 0.1.1-beta — 2026-12-10

### Added
- Application icon (`src/rasat.ico`: 16/32/48 px, XP-compatible) and README logo.
- Console `/resume` (`/devam`): list saved sessions and reopen one by number or id,
  reusing the window's session-archive path; a failed reopen leaves the current
  session untouched.
- Release packaging now scans the `skills/` tree for reparse points/junctions and
  sensitive file names (`.env*`, `*.pem`, `*.key`, `id_rsa*`, `credentials*`,
  `secrets*`) before copying; a hit fails the release.

### Fixed
- GUI preview (`--onizleme`) sample texts are fully bilingual, including file names
  (`old-cache.tmp` in English).
- GUI clipping at small window sizes: the model combo widens to the longest model
  name (drop-down width included) and status-bar panes are sized from measured text.
- File attachments: sensitive-name patterns (`credentials*`, `secrets*`, `env`
  stem) and case-variant `</DOSYA>` escapes warn/block correctly, and the full-path
  reparse check runs again at send time (TOCTOU).

### Security
- `read_file`/`list_dir` now pass the approval gate for sensitive names (`.env*`,
  `id_rsa*`, `*.pem`/`*.key`, `credentials*`, `secrets*`, home `config.yaml`/`sessions\`)
  and targets outside the working folder; YOLO is unchanged and session approval is
  per-path. Approval gate is fail-closed for unreadable args and unknown answers;
  session resume no longer writes a byte to a rejected file's partial tail; the
  session loader rejects non-user/assistant/tool roles and duplicate JSON keys;
  the exe-side default home is UNC-checked; history restore caps tool calls at 64/message.

## 0.1.0-beta — 2026-12-10

### Added
- Bilingual (English/Turkish) interface: `--lang en|tr`, `RASAT_LANG`, `config.yaml`
  `language:` and the Windows UI language pick the UI language at startup; the setup
  window (Settings) has an English/Türkçe selector saved to `.env`. Command and
  approval inputs are accepted in both languages.
- English `README.md` (default) and a full Turkish `README.tr.md` with a language
  switch, banner artwork (`docs/img/`), and reference pages
  `docs/configuration.md` and `docs/building.md`.
- MIT `LICENSE` and third-party `NOTICE.md`.
- This changelog.

## 0.0.5 — 2026-12-07 (release candidate, no tag yet)

### Added
- Threat scanner: hidden-file and shell-operator rules for memory writes.
- Live DeepSeek round trip verified inside Windows XP SP3.

### Changed
- `config.yaml`, `SOUL.md`, `.env` and `MEMORY.md` are verified and read through a
  single handle, closing the reparse-point TOCTOU window.
- Approval-mode values in `config.yaml` follow Hermes quoting semantics exactly; an
  indented list under the same key is rejected.
- Session files reject a reparse-point base directory.
- Redaction: split camelCase names, additional secret suffixes, URL password masking,
  and a required whitespace after the auth scheme word.

### Fixed
- Missing `.env` no longer produces a warning.
- Session file names with a trailing dot or space are rejected.

## 0.0.4 — 2026-12-07

### Added
- Hermes-compatible memory: `MEMORY.md` and `USER.md`, injected into every turn, with
  an atomic batch `memory` tool and per-store character budgets.
- Skills: `skills_list` and `skill_view` over `skills/<name>/SKILL.md`, read-only.
- `config.yaml` (strict subset) and `SOUL.md` feeding the system prompt.
- Session logs: one `sessions/<id>.jsonl` file per session, written with a
  create-time owner-only DACL.
- Zero-token context pruning and a retry policy (3 attempts, `429`/`5xx`/timeout;
  never after the first streamed byte; `413` prunes once and retries).
- Structural secret redaction for every session line written to disk.

### Security
- Six review rounds (r10–r15, ~55 findings closed): YAML approval-mode gate with two
  independent parsers, whole-document character scan (U+2028/U+2029/NEL, invalid
  UTF-8, bidi), Unicode folding in the threat scanner, JSON-level redaction with
  fail-closed behaviour, path checks for hidden files, reparse points and UNC.

## 0.0.3 — 2026-12-06

### Added
- Native Win32 GUI: main window, inline approval panel, stop button, working-folder
  picker, YOLO checkbox, "New session" and a setup window.
- Setup window writes provider settings to `.env`; the API key is a password field and
  a saved key is never displayed again.
- Shared CLI/GUI application layer.

### Security
- Findings from review rounds r6–r9 closed (GUI lifetime/queue, approval formatting,
  path normalization, stream sanitizing, terminal hardening).

### Verified
- Windows XP SP3 and Windows 2000 SP4 virtual machines, plus a live DeepSeek turn.

## 0.0.2 — 2026-12-06

### Added
- Agent loop with tool calls and a streaming (SSE) transport.
- Four tools: `terminal` (Job Object process tree), `read_file`, `write_file`,
  `list_dir`.
- Fail-closed approval gate: a command is auto-approved only when every segment uses a
  safe command word and there is no redirection or variable expansion.
- `chat` and `run` CLI commands, `--yolo`.

### Security
- Hardening from review rounds r3–r5: strict UTF-8, header injection rejection, output
  sanitizing, chunked-body and half-response handling, SSE fail-closed accumulator,
  Job Object limits and cancellation.

### Verified
- Eight test binaries green on Windows XP SP3 and Windows 2000 SP4; live DeepSeek turn
  on Windows 11.

## 0.0.1 — 2026-12-06

### Added
- Project skeleton with an XP/2000 import allowlist audit and a `GetThreadId` shim.
- HTTPS client: BearSSL TLS 1.2 with embedded root certificates, cJSON, `--test net`
  (DNS/TCP/TLS/HTTP stages) and `ask`.

