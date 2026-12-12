# Self-improve (staged)

Once a week, Claude reads the latest coverage and clang-tidy reports from
`main`'s CI, picks **one** small item, and opens a PR on a `bot/*` branch. A
human reviews and merges it. **Nothing is merged automatically**; there is no
auto-merge step in the workflow. This is the staged first phase.

## Parts

| File | What it does |
|---|---|
| `.github/workflows/self-improve.yml` | The weekly job. Off unless `SELF_IMPROVE_ENABLED` is `true`. Skips if a `bot/*` PR is already open. |
| `.github/self-improve/PROMPT.md` | What the bot is told to do. |
| `tools/check-bot-pr.sh` | The guardrails, as code. |
| `.github/workflows/bot-guard.yml` | Runs the guardrails on every `bot/*` PR. |

## Guardrails

Enforced by `tools/check-bot-pr.sh`, not by the prompt. A violation fails the
`Bot guard` check:

- Protected paths: `.github/`, `.clang-tidy`, the `tools/check-*.sh` scripts,
  `cmake/`, `packaging/`, `assets/`, `fuzz/`, `CMakeLists.txt` (only the
  version line may change), and the code that parses untrusted input or holds
  secrets: the updater and signature verification, auth and token storage,
  the OAuth loopback server, the MIME, message and HTML parsers, the
  sanitizer, the IMAP client and SMTP sender, and the limits.
- At most 15 files and 400 changed lines. One item per PR.
- The version is bumped and `CHANGELOG.md` is updated (the project rule).
- No deleted tests, and no `NOLINT`, `QSKIP`, `#if 0` or coverage-exclusion
  markers in added lines.

`bot-guard.yml` uses `pull_request_target` and takes the checker from the base
branch, so a bot PR can't weaken the guard by editing it. The bot's token has
no `workflow` scope, so it can't push workflow changes either.

The normal CI jobs (build, sanitizers, fuzz, coverage with its 88% floor,
clang-tidy) run on bot PRs as on any other.

## Setup

1. Repository secret `ANTHROPIC_API_KEY`.
2. Repository secret `BOT_TOKEN`: a fine-grained personal access token for this
   repository only, with Contents and Pull requests read/write, and **no**
   Workflows permission. A PR pushed with the default `GITHUB_TOKEN` doesn't
   trigger CI, which is why the bot needs its own token.
3. After this PR is merged, set the repository variable
   `SELF_IMPROVE_ENABLED` to `true`, and run the workflow once by hand
   (Actions > Self-improve > Run workflow) to see what it opens.
4. Optional: make `Bot guard` a required check in branch protection.

## Kill switch

Delete the `SELF_IMPROVE_ENABLED` variable (or set it to anything but `true`).
The job then doesn't run. Closing the open bot PR lets the next run start.

## Turning on auto-merge later

Not part of this phase. Before adding it, review a few weeks of bot PRs, make
`Bot guard` and the other checks required in branch protection, and add the
merge as its own workflow gated by a separate variable, so it can be turned
off independently of the bot.
