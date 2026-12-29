---
paths:
  - "src/**"
  - "application.fam"
---

# Build

- ufbt compiles only the files listed in `sources` in `application.fam`: a new `.c` file goes there, a deleted one comes out. Drivers go to a pack at the end of the file, not to the app; the manifest is executed, so a function defined in it does not see `App`.
- The Flipper SDK is pinned to 1.5.1 (API 88.2) because the `.fap` inherits its API version from the SDK. The pin appears in `.github/workflows/ci.yml`, `.github/workflows/release.yml`, the default `SDK_BRANCH` in `scripts/ufbt`, the badges in `README.md` and `docs/index.html`, and `CHANGELOG.md`; change them together. The build instructions in both lead with `scripts/ufbt` (pinned, matches the releases) and keep a global-ufbt path with plain `ufbt update` (latest stable SDK), for someone who wants to match their own, usually newer, firmware.
- `src/radio/wmbus_hal_rx.c` overrides the weak `wmbus_hal_rx_drain`, `wmbus_hal_rx_rearm`, `wmbus_hal_rx_is_set_up` and `wmbus_hal_rx_answers` defined in `src/radio/wmbus_worker.c`; dropping the file from `sources` silently falls back to the weak stubs and the app receives nothing.
