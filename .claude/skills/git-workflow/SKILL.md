---
name: git-workflow
description: Rules for branch names, commits, pushes, updating a branch and handing it to the owner. Use when you create a branch, commit, push, rebase or report finished work.
allowed-tools: Bash(git status), Bash(git status *), Bash(git diff *), Bash(git log *), Bash(git rev-parse *), Bash(git switch *), Bash(git pull *), Bash(git rebase *), Bash(git add *), Bash(git commit *), Bash(git push), Bash(git push *), Bash(git branch *)
---

# Git workflow

## Hard limits

- Never commit on `main`, never push to `main`, never merge into `main`. Git hooks refuse it for agents. Only the owner merges, with `/merge-main`: it is theirs to type, even when they ask you in chat to merge.
- No pull requests.
- Force push only as `--force-with-lease`, only to your own task branch.
- Never create or push tags, never publish a release: only the owner does, with `/release-tag`. Git hooks refuse a tag push for agents.

## Branch names

- `<type>/<topic>`; `topic`: 1–3 lowercase English words, kebab-case.
- Examples: `feat/kamstrup-mc21`, `fix/s1-sync`, `docs/drivers`.
- One branch per task; never reuse a merged branch.

## Commits

- Format: `<type>: <imperative summary, lowercase, no period, ≤ 72 chars>`; optional body with the why. A driver commit: `drivers/<manufacturer>: add <product>`.
- Types: `feat`, `fix`, `refactor`, `test`, `docs`, `chore`, `ci`.
- English. End with the harness's `Co-Authored-By` trailer.
- Commit only when the owner asked or the task includes it.

## Push

- Push only when the owner asks. First push: `git push -u origin <branch>`.

## Update a branch

- `git pull --rebase origin main`.
- Already pushed → `git push --force-with-lease`.

## Hand-off

First see that nothing you or a subagent started still runs: `ps -axo pid,ppid,etime,command | awk -v p=$PPID '$2 == p'` lists what this session runs (its own shell too). Stop leftovers with `kill -- -PID`, which takes the programs of that shell along. A subagent that "is waiting on its own background work" after its report has left some.

Report:

1. Branch.
2. What was checked: `make -C tests check`, `scripts/ufbt` (or that it is not bootstrapped), hardware test or not.
3. Proposed squash commit message (format above). Store it for the merge: `git config branch.<branch>.description "<message>"`.
4. The owner types `/merge-main` (a message after it replaces the stored one): a dialog asks them, then `scripts/merge-main` squash-merges, runs the gates, pushes and deletes the local branch. Everything must be committed first. If the command does not work in their app, `scripts/merge-main` in a terminal does the same, or by hand:
   ```sh
   git switch main && git pull --ff-only
   git merge --squash <branch>
   git commit -m "<squash message>"
   git push
   git branch -D <branch>   # plus `git push origin --delete <branch>` if it was pushed
   ```
5. Docs checked (CLAUDE.md rule): what was updated or deleted, or «no doc changes needed».
