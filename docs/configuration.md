# Configuration reference

[← Back to README](../README.md)

## Settings and precedence

| Setting | Environment | `.env` | `config.yaml` | Default |
| --- | --- | --- | --- | --- |
| Provider | `RASAT_PROVIDER` | `RASAT_PROVIDER` | — | `opencode-go` |
| API key | provider's key variable (e.g. `OPENCODE_GO_API_KEY`; `OPENCODE_API_KEY` accepted for OpenCode Go) | same | not read (ignored for safety) | — |
| Base URL | `RASAT_BASE_URL` | `RASAT_BASE_URL` | `base_url` | provider default (`https://opencode.ai/zen/go/v1`) |
| Model | `RASAT_MODEL` | `RASAT_MODEL` | `model` | provider default (`deepseek-v4.1-flash`) |
| Approval mode | `RASAT_APPROVAL_MODE` | not read | `approvals.mode` | `manual` |
| Interface language | `RASAT_LANG` or `--lang en\|tr` | `RASAT_LANG` | `language` | Windows display language |
| Home folder | `RASAT_HOME` or `--home <dir>` | not read | not read | folder next to `rasat.exe` |

Precedence is environment, then `.env`, then `config.yaml`, then the default. The API
key is only read from the environment or `.env`; `api_key` in `config.yaml` is
deliberately ignored. Approval mode is taken from the environment variable or
`config.yaml`, never from `.env`. `--provider` and `--model` on `ask`, `chat` and `run`
override everything for that session only.

## Home folder (`--home` / `RASAT_HOME`)

One rule decides where every state file goes, in this order:

1. `--home <dir>` on the command line (also accepted by `ask`, `chat`, `run`,
   `models` and `skills`),
2. the `RASAT_HOME` environment variable,
3. the folder next to `rasat.exe` (portable default).

The value must be an absolute local drive path (`C:\rasat-home`); relative paths, UNC
shares and device prefixes are rejected instead of resolved against the current
directory. The chosen folder holds **all** of the following:

```text
<home>\config.yaml          optional settings
<home>\.env                 optional API key and provider overrides
<home>\SOUL.md              optional system-prompt persona file
<home>\memories\MEMORY.md   agent notes, injected into every turn
<home>\memories\USER.md     user profile, injected into every turn
<home>\models_cache.json    model list cache (one record per provider, 24 h)
<home>\skills\<name>\SKILL.md
<home>\sessions\<id>.jsonl  one JSONL file per session
<home>\ca.pem               optional TLS trust override
```

If `RASAT_HOME` points somewhere else, that folder needs its own `.env` (or the key
must come from the environment); the exe folder is no longer consulted. The bundled
`skills/` is still read from next to the executable and mirrored into
`<home>\skills` on startup.

The executable refuses to read `.env`, `config.yaml`, `SOUL.md` or `ca.pem` through
junctions, symlinks or UNC paths.


## `config.yaml`

Rasat reads a small, strict subset of YAML. A malformed document is rejected rather
than guessed at, and approval mode falls back to `manual`.

```yaml
model: deepseek-v4.1-flash
base_url: https://opencode.ai/zen/go/v1
approvals:
  mode: manual        # manual / normal (ask) or off / yolo (no asking)
memory:
  memory_enabled: true
  user_profile_enabled: true
  memory_char_limit: 2200
  user_char_limit: 1375
context_file_max_chars: 20000
```

## `.env`

```dotenv
OPENCODE_GO_API_KEY=sk-...
RASAT_BASE_URL=https://opencode.ai/zen/go/v1
RASAT_MODEL=deepseek-v4.1-flash
```

