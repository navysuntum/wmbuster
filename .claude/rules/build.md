---
paths:
  - "src/**"
  - "application.fam"
---

# Build

- ufbt compiles only the files listed in `sources` in `application.fam`: a new `.c` file goes there, a deleted one comes out.
- The Flipper SDK is pinned to 1.5.1 (API 88.2) because the `.fap` inherits its API version from the SDK. The pin appears in `.github/workflows/ci.yml`, `.github/workflows/release.yml`, the badges in `README.md` and `docs/index.html`, and `CHANGELOG.md`; change them together. The build instructions in both use plain `ufbt update` (latest stable SDK): someone building from source matches their own, usually current, firmware.
- `src/radio/wmbus_hal_rx.c` overrides a weak `wmbus_hal_rx_drain` defined in `src/radio/wmbus_worker.c`; dropping the file from `sources` silently falls back to the weak stub and the app receives nothing.
