---
name: release
description: Prepare a versioned release of the .fap (version bump, CHANGELOG section, tag hand-off). Use when the owner asks to cut, prepare or tag a release.
---

# Release

Pushing a `v*.*.*` tag runs `.github/workflows/release.yml`: it builds the `.fap` and uses the `## [x.y.z]` section of `CHANGELOG.md` as the release notes.

1. Agree the version with the owner (Semantic Versioning; the CHANGELOG `[Unreleased]` entries decide major/minor/patch).
2. On a `chore/release-x.y.z` branch:
   - set `fap_version="x.y.z"` in `application.fam`;
   - rename `## [Unreleased]` in `CHANGELOG.md` to `## [x.y.z] — YYYY-MM-DD` (today) and add an empty `## [Unreleased]` above it. The heading must match `## [x.y.z]` exactly, or the release falls back to auto-generated notes.
3. Commit `chore: release x.y.z` and hand off with the `git-workflow` skill.
4. Never tag yourself. Give the owner the commands to run after the merge:
   ```sh
   git switch main && git pull --ff-only
   git tag vx.y.z && git push origin vx.y.z
   ```
