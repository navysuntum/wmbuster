---
name: merge-main
description: Squash-merge the current task branch into main and push. Only the owner can start it, by typing /merge-main.
disable-model-invocation: true
argument-hint: "[commit message]"
---

# Merge into main

The owner typed this command. A hook (`scripts/hooks/claude-owner-command.sh`) has already run `scripts/merge-main`, which asked the owner in a dialog and did the merge itself. Its report is in your context, in lines that start with `merge-main:`.

Do no git writes. Only report, in the owner's language:

- `MERGED`: the commit on `main`, the deleted branch, and the command for a leftover remote branch if the report names one.
- `NOT MERGED` or `NOT DONE`: the reason, and what fixes it. Fix something on the task branch only if the owner asks. They type `/merge-main` again themselves.
- No `merge-main:` line at all: the hook did not run in this app, and nothing was merged. The owner can run `scripts/merge-main` in a terminal.
