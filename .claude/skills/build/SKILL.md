---
name: build
description: Build the .fap, flash or launch it on a Flipper, and bootstrap, update or reset the project-local ufbt toolchain (scripts/ufbt). Use when asked to build, compile, flash or run the app on the Flipper, or when ufbt fails.
---

# Build

`scripts/ufbt` is ufbt with no global install. On its first run it puts a Python venv with ufbt and the Flipper SDK + toolchain into `<repo>/.ufbt/` (gitignored). It passes every argument to ufbt and runs from the repo root.

**Never install ufbt globally** (pip, pipx, brew) on the owner's machine, and don't suggest it. The owner's rule: no permanent installs on the system for this project.

## First run

`scripts/ufbt --bootstrap-only` (or plain `scripts/ufbt`, which also builds). It downloads about 1 GB and takes minutes: run it with `run_in_background` or a long timeout. The Stop hook and pre-push hook never bootstrap; until this has run they skip the ufbt half of the gate, and the hand-off must say so.

## Commands

| Task | Command |
|---|---|
| Build → `dist/wmbuster.fap` | `scripts/ufbt` |
| Host tests (no SDK needed) | `make -C tests check` |
| Flash + start on a Flipper | `scripts/ufbt launch` |
| Flipper CLI / logs | `scripts/ufbt cli` |
| SDK state | `scripts/ufbt status` |
| RAM use (build / Flipper) | `scripts/ram static` / `scripts/flipper worst-case`: the `ram-check` skill, which also says how to build another version beside this one |
| Drive the app on the Flipper: keys, screenshots, restore the owner's files | `scripts/flipper -h` |

Only the owner has the Flipper: ask before `launch`, `cli` or `scripts/flipper`, and leave hardware checks to the owner.

## SDK version

The first run installs SDK 1.5.1, the same pin as CI (`UFBT_SDK_BRANCH=x.y.z` overrides it on the first run only). To switch later: `scripts/ufbt update --branch=x.y.z`. A pin change goes everywhere listed in `.claude/rules/build.md`.

## When it breaks

- Interrupted first run: run `scripts/ufbt` again. The SDK step reruns until it has finished once (`.ufbt/.sdk-installed`).
- Broken venv or SDK: `rm -rf .ufbt`, then bootstrap again.
- Python too old for ufbt: `UFBT_PYTHON=/path/to/python3.x scripts/ufbt` after `rm -rf .ufbt/venv`.
- Undefined references or a missing file: check `sources` in `application.fam` (`.claude/rules/build.md`).
