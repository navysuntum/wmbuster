#!/bin/sh
# UserPromptExpansion hook: runs scripts/<command> when the owner types
# /merge-main or /release-tag. What it prints reaches the agent as context.
# Always exits 0, so the agent gets the report of a refusal too.
input="$(cat)"
field() { printf '%s' "$input" | jq -r "$1 // empty" 2>/dev/null; }

if ! command -v jq >/dev/null 2>&1; then
    echo "merge-main / release-tag: NOT DONE: jq is missing"
    exit 0
fi
name="$(field .command_name)"
case "$name" in
    merge-main|release-tag) ;;
    *) exit 0 ;;
esac
if [ -n "$(field .agent_id)" ]; then
    echo "$name: NOT DONE: called from a subagent"
    exit 0
fi

script="$(cd "$(dirname "$0")/.." && pwd)/$name"
# The session may work in a worktree of this repo: run it there.
cd "$(field .cwd)" 2>/dev/null || true
sh "$script" "$(field .command_args)" 2>&1
exit 0
