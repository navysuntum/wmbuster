---
name: release-tag
description: Tag the version on main and push the tag, which publishes the GitHub release. Only the owner can start it, by typing /release-tag.
disable-model-invocation: true
argument-hint: "[x.y.z]"
---

# Tag the release

The owner typed this command. A hook (`scripts/hooks/claude-owner-command.sh`) has already run `scripts/release-tag`, which asked the owner in a dialog and pushed the tag itself. Its report is in your context, in lines that start with `release-tag:`.

Do no git writes. Only report, in the owner's language:

- `TAGGED`: the tag and its commit. Then wait for the release build (`gh run list --workflow release.yml`, `gh run watch <id> --exit-status`) and give the release link, or the reason if the build failed.
- `NOT TAGGED` or `NOT DONE`: the reason, and what fixes it. Prepare a new version (the `release` skill) only if the owner asks. They type `/release-tag` again themselves.
- No `release-tag:` line at all: the hook did not run in this app, and nothing was tagged. The owner can run `scripts/release-tag` in a terminal.
