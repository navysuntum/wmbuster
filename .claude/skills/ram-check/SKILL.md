---
name: ram-check
description: Measure the app's RAM use from the build (scripts/ram static) and on a Flipper (scripts/ram device), compare before and after a change, and find what to cut. Use when a change adds per-meter fields, static buffers or tables, before a release, or when the app crashes, reboots the Flipper or reports out of memory on launch.
---

# RAM check

The app runs close to the Flipper's heap limit. The loader puts the whole `.fap` image (code, rodata, data, bss) into the heap, and `WmbusApp` (mostly the 32-row meter table) comes on top. A change that adds a few KB can make a launch run out of memory and reboot the Flipper, as the first 1.10.0 build did.

Last measured (1.10.0, 2026-12-20, Unleashed firmware): about 110 KB free after a clean boot, the app uses about 81–83 KB, and 26–27 KB stay free while it runs.

## 1. Static (no Flipper needed)

After `scripts/ufbt`:

```sh
scripts/ram static [--top N]
```

It prints the sections the loader puts in RAM, `sizeof` of `WmbusApp`, `WmbusMeter` and `DetailModel`, and the biggest static buffers. A field in `WmbusMeter` costs 32 times its size.

To compare with the code before your change, run `git stash`, then `scripts/ufbt && scripts/ram static`, then `git stash pop`, and rebuild.

## 2. On the Flipper

Ask the owner first (the `build` skill: only the owner has the Flipper). The port must be free: qFlipper, lab.flipper.net and `scripts/ufbt cli` hold it.

```sh
scripts/ufbt launch           # install the build to test
scripts/ram device --reboot   # clean minimum; omit to skip the reboot
```

It closes the app, reads `free`, opens the `.fap` with `loader open`, reads `free` again and closes the app (`--keep-open` leaves it running). It finds the `.fap` under `/ext/apps/<fap_category>/`, one folder deep included; `--app PATH` overrides that. `--min-free KB` exits 1 when less heap stays free while the app runs.

- Compare builds only with the same launch method and in the same session: free heap with the app closed varies by 10 KB or more (for example while qFlipper is connected).
- A low "lowest since boot" number together with normal running numbers means the load itself ran short.
- `scripts/ufbt launch` installs to `/ext/apps/<fap_category>/`. If the owner keeps the app elsewhere (for example in `Sensors/`), don't leave a second copy behind: ask which one to keep.

## 3. Cutting

Look first for buffers that are written but never read, copies made only to stage data, buffers needed only while a scene is open or a file is read (allocate them then), and per-meter fields that can be narrower. After a cut, measure again and give before and after numbers in the commit message.
