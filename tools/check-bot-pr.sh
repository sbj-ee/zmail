#!/bin/sh
# Guardrails for pull requests opened by the self-improve bot (bot/* branches).
# CI runs this on those PRs (.github/workflows/bot-guard.yml); the rules live
# here, in code a human reviews, not in the bot's prompt. Any violation fails
# the check. Usage: tools/check-bot-pr.sh [BASE_REF] [HEAD_REF]
# Run from anywhere in the repository. See docs/SELF-IMPROVE.md.
set -eu
cd "$(git rev-parse --show-toplevel)"
BASE="${1:-origin/main}"
HEAD="${2:-HEAD}"

MAX_FILES=15
MAX_LINES=400

# Paths the bot may never touch: they parse untrusted input, hold secrets or
# sign/verify updates, define how the project is built, tested and released,
# or are the guardrails themselves. A human reviews changes to these.
BLOCKED='^(\.github/|\.clang-tidy$|tools/check-.*\.sh$|cmake/|packaging/|docs/RELEASING\.md$|LICENSE$|assets/|fuzz/|CMakeLists\.txt$'
BLOCKED="$BLOCKED"'|src/core/(Update|UpdateChecker|UpdateSigningKey|Minisign|AuthManager|TokenStore|LoopbackServer|Pkce|RawMime|MessageParser|MimeBuilder|HtmlSanitizer|ImapClient|SmtpSender|CalendarInvite|AuthResults|Limits|ServerLimits)\.(cpp|h)'
BLOCKED="$BLOCKED"'|src/ui/(Update(Dialog|Manager)|HtmlFit)\.(cpp|h))'

bad=0
fail() { echo "bot-guard: $*" >&2; bad=1; }

changed="$(git diff --name-only "$BASE"..."$HEAD")"
[ -n "$changed" ] || { echo "bot-guard: no changes" >&2; exit 1; }

# 1. Blocked paths. CMakeLists.txt is blocked except for the version line,
#    which every PR must bump (checked in 3).
for f in $changed; do
    if printf '%s\n' "$f" | grep -Eq "$BLOCKED"; then
        if [ "$f" = CMakeLists.txt ]; then
            other="$(git diff -U0 "$BASE"..."$HEAD" -- CMakeLists.txt | grep -E '^[+-][^+-]' | grep -vE '^[+-]project\(zmail VERSION ' || true)"
            [ -z "$other" ] || fail "CMakeLists.txt: only the project() version line may change"
        else
            fail "touches a protected path: $f"
        fi
    fi
done

# 2. Size: one small item per PR.
nfiles="$(printf '%s\n' "$changed" | wc -l)"
nlines="$(git diff --numstat "$BASE"..."$HEAD" | awk '{s += $1 + $2} END {print s + 0}')"
[ "$nfiles" -le "$MAX_FILES" ] || fail "$nfiles files changed (max $MAX_FILES)"
[ "$nlines" -le "$MAX_LINES" ] || fail "$nlines lines changed (max $MAX_LINES)"

# 3. The project rule: every PR bumps the version and adds a changelog entry.
ver() { git show "$1:CMakeLists.txt" | sed -nE 's/^project\(zmail VERSION ([0-9.]+).*/\1/p'; }
[ "$(ver "$BASE")" != "$(ver "$HEAD")" ] || fail "version in CMakeLists.txt not bumped"
printf '%s\n' "$changed" | grep -qx 'CHANGELOG.md' || fail "CHANGELOG.md not updated"

# 4. No test deletions: the bot adds tests, it doesn't remove them.
deleted="$(git diff --name-only --diff-filter=D "$BASE"..."$HEAD" -- tests/ || true)"
[ -z "$deleted" ] || fail "deletes tests: $deleted"

# 5. No gaming the metrics: suppressions and disabled tests in added lines.
added="$(git diff -U0 "$BASE"..."$HEAD" -- src tests | grep -E '^\+[^+]' || true)"
if printf '%s\n' "$added" | grep -Eq 'NOLINT|QSKIP|#if 0|// *coverage|GCOVR_EXCL|LCOV_EXCL'; then
    fail "adds a lint/coverage suppression or skips a test (NOLINT, QSKIP, #if 0, GCOVR_EXCL, LCOV_EXCL)"
fi

if [ "$bad" -eq 0 ]; then
    echo "bot-guard: ok ($nfiles files, $nlines lines)"
fi
exit "$bad"
