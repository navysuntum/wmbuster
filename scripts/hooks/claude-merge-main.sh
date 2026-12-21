#!/bin/sh
# UserPromptExpansion hook: runs scripts/merge-main when the owner types
# /merge-main. What it prints reaches the agent as context. Always exits 0,
# so the agent gets the report of a refusal too.
input="$(cat)"
field() { printf '%s' "$input" | jq -r "$1 // empty" 2>/dev/null; }

if ! command -v jq >/dev/null 2>&1; then
    echo "merge-main: NOT MERGED: jq is missing"
    exit 0
fi
[ "$(field .command_name)" = "merge-main" ] || exit 0
if [ -n "$(field .agent_id)" ]; then
    echo "merge-main: NOT MERGED: called from a subagent"
    exit 0
fi

script="$(cd "$(dirname "$0")/.." && pwd)/merge-main"
# The session may work in a worktree of this repo: merge the branch there.
cd "$(field .cwd)" 2>/dev/null || true
sh "$script" "$(field .command_args)" 2>&1
exit 0
