---
paths:
  - "scripts/flipper*"
  - "scripts/ram*"
  - "scripts/test_flipper.py"
---

# Tools for the Flipper

- Run `make -C tests check-flipper` after a change (a fake Flipper, 25 s, no device; not part of `check`). A new command gets a test there, its refusals too.
- No new dependencies: only what the toolchain's python3 in `.ufbt/` has. The link (`Cli`, `Rpc`) is in `scripts/flipper_link.py`, once for both tools.
- Keys go out only through `Session.press` in the app, and through `launch` on the way to it, which looks at the screen before every OK. `cli_key` presses without a look, where an RPC session would spoil the measurement: only inside `launch`, `dismiss_crash` and `worst-case`, right after the screen was seen or is known from the step before. The same holds for the keys that `scan_port_closed` sends with `Cli.leave`. Never offer it as a command or option. The restore of `worst-case` sends only the releases, for a key that an interruption left down. Why: in one test run keys went on after the app had closed and reached the owner's files in `/ext/subghz`.
- `worst-case` sets `run.step` before each new step and reads the heap through `run.heap`: the line about a reboot is made of them.
- The fake in `test_flipper.py` behaves as the firmware's source says, not as the tool expects: a wrong fake once made a wrong fix of `Rpc.stop` pass every test, and it failed on the device.
- A command that can change the card first asks for the snapshot (`Snapshot()`). `/ext/subghz` is never written.
- End an RPC session before a step that opens a menu or the app: what is allocated while it is open leaves a 16 KB hole in the heap, and the firmware then refused 4 of 10 launches.
