---
name: release
description: Prepare a versioned release of the .fap (version bump, CHANGELOG section, tag hand-off). Use when the owner asks to cut, prepare or tag a release.
---

# Release

Pushing a `v*.*.*` tag runs `.github/workflows/release.yml`: it builds the `.fap` and uses the `## [x.y.z]` section of `CHANGELOG.md` as the release notes.

1. Agree the version with the owner (Semantic Versioning; the CHANGELOG `[Unreleased]` entries decide major/minor/patch).
2. In the branch of the change being released, not a separate release branch (the owner's rule: the fix or feature and its version ship as one squash):
   - set `fap_version="x.y.z"` in `application.fam`;
   - rename `## [Unreleased]` in `CHANGELOG.md` to `## [x.y.z] — YYYY-MM-DD` (today) and add an empty `## [Unreleased]` above it. The heading must match `## [x.y.z]` exactly, or the release falls back to auto-generated notes.
   - at the bottom of `CHANGELOG.md`, point `[Unreleased]:` at `compare/vx.y.z...HEAD` and add `[x.y.z]: …/compare/v<previous>...vx.y.z`.
3. Commit `chore: release x.y.z` as the branch's last commit and hand off with the `git-workflow` skill; the proposed squash message stays the change's own (`fix: ...`, `feat: ...`).
4. Never tag yourself. After `/merge-main` the owner types `/release-tag`: a dialog asks them, then `scripts/release-tag` tags the version on `origin/main` and pushes the tag. If the command does not work in their app, `scripts/release-tag` in a terminal does the same, or by hand:
   ```sh
   git switch main && git pull --ff-only
   git tag vx.y.z && git push origin vx.y.z
   ```
