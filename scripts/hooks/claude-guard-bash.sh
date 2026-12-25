#!/bin/sh
# PreToolUse hook for Bash: refuse commands that bypass git hooks or the main-branch guard,
# and loops that wait for a program by its name and may never end.
# Cases for both sides, allowed and refused: test_guard_bash.py.
input="$(cat)"
if command -v jq >/dev/null 2>&1; then
    cmd="$(printf '%s' "$input" | jq -r '.tool_input.command // empty' 2>/dev/null)" || cmd="$input"
else
    cmd="$input"
fi

why=""
match() { printf '%s\n' "$cmd" | grep -Eq $2 -- "$1"; }

if match '--no-verify'; then
    why="skips git hooks"
elif match 'git[^;&|]*[[:space:]]commit[^;&|]*[[:space:]]-[a-zA-Z]*n[a-zA-Z]*([[:space:]]|$)'; then
    why="\`git commit -n\` skips git hooks"
elif match 'CLAUDECODE'; then
    why="hides the agent marker the git hooks use to keep agents off main"
elif match 'git[^;&|]*[[:space:]]push[^;&|]*([[:space:]]--force([^-a-zA-Z]|$)|[[:space:]]-[a-zA-Z]*f([^a-zA-Z]|$)|[[:space:]]\+[^[:space:]])'; then
    why="force push other than --force-with-lease"
elif match '(^|[^[:alnum:]_-])gh[[:space:]]+([^;&|]*[[:space:]])?release[[:space:]]+create'; then
    why="publishes a release; the owner does it with /release-tag"
elif command -v python3 >/dev/null 2>&1; then
    # The hooks folder is a git setting. Its name may be read or written about,
    # so this check takes the command apart; without python3 the name is refused.
    # An empty reason with a non-zero status means the check itself broke.
    why="$(printf '%s' "$cmd" | python3 -B "$(dirname "$0")/guard_bash.py" 2>/dev/null)"
    status=$?
    if [ "$status" -eq 3 ]; then
        printf '%s\n' "$why" >&2
        exit 2
    fi
    [ "$status" -eq 0 ] || why="${why:-scripts/hooks/guard_bash.py failed}"
elif match 'hookspath|GIT_CONFIG' -i; then
    why="redirects git hooks"
fi

[ -z "$why" ] && exit 0
echo "Blocked by project policy ($why). Quality gates and the main-branch guard must not be bypassed (CLAUDE.md). Fix the failing check or work on a branch, or ask the owner to run this command themselves." >&2
exit 2
