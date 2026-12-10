<p align="center">
  <img src="docs/img/banner.jpg" alt="Rasat Agent — a tiny AI agent for Windows XP and newer" width="100%">
</p>

<p align="center">
  <img src="docs/img/logo.png" alt="Rasat Agent logo" width="80">
</p>

<p align="center">
  <b>English</b> · <a href="README.tr.md">Türkçe</a>
</p>

<p align="center">
  <img alt="Version 0.1.1 beta" src="https://img.shields.io/badge/version-0.1.1--beta-e8b662">
  <img alt="Windows XP SP3 and newer" src="https://img.shields.io/badge/Windows-XP%20SP3%2B-1f3a68">
  <img alt="Single 1.5 MB executable" src="https://img.shields.io/badge/size-1.5%20MB-2d6a4f">
  <img alt="No dependencies" src="https://img.shields.io/badge/dependencies-none-2d6a4f">
  <img alt="MIT license" src="https://img.shields.io/badge/license-MIT-555">
</p>

**Rasat** (Turkish for *observation*) is a self-contained AI agent for Windows machines
that modern tooling has left behind. One statically linked `rasat.exe` gives you a chat
CLI, a native Win32 window, local tools and persistent memory — on anything from
Windows XP SP3 to Windows 11, with no installer, no runtime and no extra DLLs.

It talks to 20 built-in model providers (OpenAI-compatible and Anthropic Messages APIs),
brings its own TLS stack, and stores memory, skills and sessions in the file formats of
Nous Research's **Hermes Agent**, so an existing Hermes home
folder can be pointed at it.

> **Status:** `v0.1.1-beta`. The interface speaks **English and Turkish** and follows your
> Windows display language by default. See [Known limitations](#known-limitations).

## Contents

- [Highlights](#highlights)
- [Download and verify](#download-and-verify)
- [Quick start](#quick-start)
- [Usage](#usage)
- [Providers](#providers)
- [Language](#language)
- [Memory and skills](#memory-and-skills)
- [Security model](#security-model)
- [Known limitations](#known-limitations)
- [Building from source](#building-from-source)
- [Credits and license](#credits-and-license)

## Highlights

| | |
| --- | --- |
| **Runs where others don't** | Windows XP SP3 and newer; Windows 2000 SP4 experimental. Every build is checked by an import audit that fails if any Vista+ API sneaks in. |
| **One file** | About 1.5 MB, statically linked against the system MSVCRT only. Copy it to a folder and run it. |
| **CLI and GUI** | `chat`, one-shot `ask` / `run`, and a native window with transcript, stop button, inline approval panel, `/` command suggestions, reasoning-level picker and file attachments (Ctrl+O or drag and drop). |
| **Real tools** | `terminal` (through `cmd.exe`, inside a Job Object), `read_file`, `write_file`, `list_dir`, `memory`, `skills_list`, `skill_view`. |
| **You stay in control** | Risky tool calls wait for an explicit yes. Unclear answers, empty lines and closed input are always treated as *no*. |
| **Secrets stay out of logs** | Session logs pass through a structural redactor that masks the active key, auth headers, URL credentials and `.env`-style assignments before anything reaches disk. |
| **Own TLS** | BearSSL with TLS 1.2 and embedded root certificates, so HTTPS works on systems whose own TLS stack is long out of date. |
| **Hermes-compatible** | `memories/MEMORY.md`, `memories/USER.md`, `skills/<name>/SKILL.md`, `SOUL.md`, `config.yaml`, `sessions/<id>.jsonl`, plus 24 bundled Hermes skills. |

<p align="center">
  <img src="docs/img/screenshot-en.png" alt="Rasat Agent window on Windows XP SP3" width="720"><br>
  <sub>The window interface on Windows XP SP3 (preview mode, no network).</sub>
</p>

## Download and verify

Download `rasat-v0.1.1-beta-win32.zip` and `SHA256SUMS.txt` from the
[Releases](../../releases) page. Verify both the archive and the executable with the
tool that ships with Windows:

```bat
certutil -hashfile rasat-v0.1.1-beta-win32.zip SHA256
certutil -hashfile rasat.exe SHA256
```

Both values must match the lines in `SHA256SUMS.txt`.

The package contains `rasat.exe`, the bundled `skills\` folder, `README.md`, `LICENSE`
and `NOTICE.md`. Unzip it to a local folder such as `C:\rasat\` (not a network share).

## Quick start

1. **Start it.** Double-click `rasat.exe`. On first run a setup window asks for the
   provider, model and API key and saves them to `.env` in the home folder.
   Prefer the console? Set the key in the environment instead:

   ```bat
   set OPENCODE_GO_API_KEY=sk-...
   ```

2. **Check the connection** without using the key (DNS, TCP, TLS and HTTP in four
   stages; an HTTP `401` here still means TLS works):

   ```bat
   rasat.exe --test net
   ```

3. **Ask something:**

   ```bat
   rasat.exe ask "Which Windows version is this machine running?"
   rasat.exe chat
   ```

## Usage

### Commands

| Command | What it does |
| --- | --- |
| `rasat.exe` / `rasat.exe gui` | Open the window interface |
| `rasat.exe chat [--yolo] [--effort <level>]` | Interactive chat in the console |
| `rasat.exe ask "<question>"` | Ask once, print the answer, exit |
| `rasat.exe run [--yolo] [--effort <level>] "<task>"` | Run one agent task with tools, exit when done |
| `rasat.exe models [--provider <id>] [--yenile]` | List the provider's models (`--yenile` refreshes the cache) |
| `rasat.exe skills sync` / `skills list` | Install or preview the bundled skills |
| `rasat.exe --test net` | Layered network diagnosis, no key needed |
| `rasat.exe --version` / `--help` | Version / usage |
| `rasat.exe --lang en\|tr <command>` | Interface language for this launch |

`ask`, `chat` and `run` also take `--provider <id>` and `--model <name>` for a single
session, and `--home <dir>` to choose the home folder. `--effort` accepts `none`, `low`,
`medium`, `high` and `max`; models without reasoning support reject it before any request
is sent.

### Chat commands

Type `/` in the window to see suggestions; `Tab` or `Enter` completes them.

| Command | |
| --- | --- |
| `/help` (`/yardım`) | List commands |
| `/new` (`/yeni`) | Start a fresh session |
| `/stop` (`/dur`) | Stop the running turn (Ctrl+C in the console) |
| `/model [name]` | Show or switch the model for this session |
| `/provider [id]` | Show or switch the provider |
| `/effort [level]` | Show or set the reasoning level |
| `/memory` (`/hafıza`) | Memory usage and preview |
| `/yolo on\|off\|status` | Approval mode |
| `/cwd [path]` | Show or set the folder tools run in |
| `/resume [n\|id]` (`/devam`) | Reopen a past session (console); no argument lists saved sessions |
| `/test` | Test the model connection |
| `/exit` (`/çıkış`) | Leave (console only) |

### Approvals

When a tool needs approval, Rasat shows `[y]es / [s]ession / [n]o`. Type the letter or the
whole word (the Turkish answers `e`/`evet`, `o`/`oturum`, `h`/`hayır` work in both languages):

| Input | Meaning |
| --- | --- |
| `y` / `yes` | Allow this call once |
| `s` / `session` | Allow it for the rest of the session: the same command, the same file path, or the same memory edit |
| `n` / `no` | Deny |

Anything else asks again. An empty line is not a yes; closed input (EOF) cancels the call;
repeated invalid input ends in a denial. **YOLO** mode (`--yolo`, `/yolo on`, or
`approvals.mode: yolo` in `config.yaml`) skips the question.

## Providers

The default is **OpenCode Go** with `deepseek-v4.1-flash`. Built-in providers:

OpenCode Go · OpenCode Zen · OpenRouter · DeepSeek · Anthropic · OpenAI · xAI ·
Google Gemini · Kimi / Moonshot · Z.AI / GLM · MiniMax · Mistral AI · Groq · Together AI ·
Fireworks AI · DeepInfra · NovitaAI · NVIDIA NIM · Hugging Face · Ollama Cloud

Each provider reads its own key variable (for example `OPENCODE_GO_API_KEY`,
`OPENROUTER_API_KEY`, `DEEPSEEK_API_KEY`; `OPENCODE_API_KEY` is still accepted for
OpenCode Go). Any other OpenAI-compatible endpoint works through `RASAT_BASE_URL`.

| Setting | Where | Default |
| --- | --- | --- |
| Provider | `RASAT_PROVIDER`, `--provider`, `/provider` | `opencode-go` |
| API key | provider's key variable, in the environment or `.env` | — |
| Base URL | `RASAT_BASE_URL` or `base_url` in `config.yaml` | provider default |
| Model | `RASAT_MODEL`, `--model`, `/model` or `model` in `config.yaml` | provider default |
| Approval mode | `RASAT_APPROVAL_MODE` or `approvals.mode` in `config.yaml` | `manual` |

Precedence is environment, then `.env`, then `config.yaml`, then the default. API keys
are never read from `config.yaml`. Full reference: [docs/configuration.md](docs/configuration.md).

## Language

The interface is available in English and Turkish. Rasat picks the language in this order:

1. `--lang en|tr` on the command line,
2. the `RASAT_LANG` environment variable,
3. `RASAT_LANG` in the home folder's `.env`,
4. `language: en|tr` in `config.yaml`,
5. the Windows display language (Turkish Windows → Turkish, anything else → English).

In the window, **Settings** has a language picker that saves your choice to `.env`. Chat
commands and approval answers are accepted in both languages, whichever is active.

## Memory and skills

Everything Rasat keeps lives in one **home folder**, chosen by a single rule:
`--home <dir>` › `RASAT_HOME` › the folder next to `rasat.exe`.

```text
<home>\.env, config.yaml, SOUL.md, ca.pem    optional settings
<home>\memories\MEMORY.md, USER.md           persistent memory, added to every turn
<home>\skills\<name>\SKILL.md                skills
<home>\sessions\<id>.jsonl                   one log per session (redacted)
<home>\models_cache.json                     model list cache (24 h per provider)
```

Memory edits are applied as a batch within a character budget (2,200 characters for agent
notes, 1,375 for the user profile by default); oversized writes are rejected with the
current contents so the model can retry.

The release ships **24 skills** copied unmodified from Hermes Agent v0.23.6 (MIT, Nous
Research) — only those that work with Rasat's tools. On startup they are mirrored into
`<home>\skills\`; your own skills and your edits to bundled ones are never overwritten.
The list with per-skill SHA256 hashes is in [skills/BUNDLED.md](skills/BUNDLED.md).

## Security model

- **The API key is kept out of everything Rasat records** — it is stored only in the
  environment or the home folder's `.env`, is never written to logs, sessions,
  transcripts or window titles, and is not shown again once saved.
- **Session logs are redacted on write:** the active key at every occurrence,
  `Authorization` / `Cookie` / `X-Api-Key`-style headers, common secret names
  (`*_API_KEY`, `*_TOKEN`, `*_SECRET`, `*_PASSWORD`, …), URL credentials and
  `.env`-style assignments. The redactor is guarded by a regression corpus that every
  release must pass.
- **Normal mode** auto-approves a command only when it parses cleanly, every segment
  starts with a known-safe command and there is no redirection or variable expansion.
  Everything else asks.
- **YOLO removes the question, not the risk.** The destructive-command block list is
  best-effort, not a sandbox. Run Rasat with the privileges you are willing to give the
  model, and keep backups of anything it can reach.
- Settings and state are read only through paths inside the home folder that are free
  of junctions, symlinks and UNC prefixes.

## Known limitations

- One conversation at a time. Past sessions can be reopened from the window's session
  list, or in the console with `/resume` (`/devam`).
- API-key authentication only: no OAuth login, no MCP servers, no automatic updates.
- The YOLO safety net is a deny-list, not isolation.
- `read_file` and `list_dir` ask for approval (outside YOLO) only for sensitive names
  (`.env*`, keys, `credentials*`, `secrets*`, Rasat's `config.yaml` and sessions) and
  paths outside the working folder; other reads inside the working folder are silent.
  The check compares paths as text and does not resolve junctions.
- Windows 2000 support is experimental and may regress without notice.

## Building from source

Requires MinGW-w64 i686 (win32 threads, MSVCRT; tested with niXman mingw-builds GCC
16.2.0) and Bash.

```bash
bash tools/build.sh       # build/rasat.exe + mandatory Windows XP import audit
bash tests/run_all.sh     # offline test suite, no network or API key needed
bash tools/release.sh     # release zip + dist/SHA256SUMS.txt
```

Details, test hooks and the XP / Windows 2000 verification process:
[docs/building.md](docs/building.md). Each release is started by hand in Windows XP SP3 and
Windows 2000 SP4 virtual machines. Release history:
[docs/CHANGELOG.md](docs/CHANGELOG.md).

## Credits and license

- File formats and tool behaviour are compatible with **Hermes Agent** by Nous Research
  (MIT). No Hermes source code is included; the bundled skills keep their original
  `author` and `license` fields.
- The approach to old-Windows TLS, including the certificate clock fallback, was
  inspired by **relic** by Felix Rieseberg (MIT). No relic source code is included.
- **BearSSL** (Thomas Pornin), **cJSON** (Dave Gamble and contributors) and the embedded
  root certificates are listed in [NOTICE.md](NOTICE.md).

Rasat Agent is released under the [MIT License](LICENSE).
