---
paths:
  - "scripts/flipper*"
  - "scripts/ram*"
  - "scripts/test_flipper.py"
---

# Tools for the Flipper

- Run `make -C tests check-flipper` after a change (a fake Flipper, 25 s, no device; not part of `check`). A new command gets a test there, its refusals too.
- No new dependencies: only what the toolchain's python3 in `.ufbt/` has. The link (`Cli`, `Rpc`) is in `scripts/flipper_link.py`, once for both tools.
- Keys go out only through `Session.press` in the app, and through `launch` on the way to it, which looks at the screen before every OK. Why: in one test run keys went on after the app had closed and reached the owner's files in `/ext/subghz`.
- A command that can change the card first asks for the snapshot (`Snapshot()`). `/ext/subghz` is never written.
- End an RPC session before a step that opens a menu or the app: what is allocated while it is open leaves a 16 KB hole in the heap, and the firmware then refused 4 of 10 launches.
