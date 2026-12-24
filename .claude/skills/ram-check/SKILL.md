---
name: ram-check
description: Measure the app's RAM use from the build (scripts/ram static) and on a Flipper (scripts/ram device), compare before and after a change, and find what to cut. Use when a change adds per-meter fields, static buffers or tables, before a release, or when the app crashes, reboots the Flipper or reports out of memory on launch.
---

# RAM check

The app runs close to the Flipper's heap limit. The loader puts the whole `.fap` image (code, rodata, data, bss) into the heap, and `WmbusApp` and the meter rows (allocated one per meter, up to 32, each with a second block for its APDU and text: `meter_table.c`) come on top. A change that adds a few KB can make a launch run out of memory and reboot the Flipper, as the first 1.10.0 build did.

Last measured (after 1.12.0, 2026-12-21, Unleashed unlshd-098, no reboot): about 122 KB free with the app closed, the app uses about 98 KB, and 23–24 KB stay free while it scans. With separate timing for clear and encrypted telegrams (2026-12-22, same firmware): 20 KB free after 14 minutes of scanning, 16 meters in the list. With the inner address and the chunked log (2026-12-23, `--reboot`): the app uses 105 KB and 23.4 KB stay free, against 99 and 24.6 KB for the build before; 22 KB free while it scans with the log on, 4 meters in the list. With rows allocated per meter and the drivers added after 1.14.0 (2026-12-23, `--reboot`, two runs each, 22 meters loaded): 23 KB stay free while the app runs, as in 1.14.0; 31.9 KB right after clearing the meter list; 21.6 KB while it scans with the log on, 24 meters. With the external CC1101 plugin loaded on demand and the driver ids gone (2026-12-23, launched from the Apps menu, Module Auto, 16 meters): 18 KB free, against 10.4 KB for the build before. An RPC session with the screen shown (qFlipper, lab.flipper.net) takes about 14 KB more: with 16 meters it left 4.3 KB (6 of 6 runs survived), with 24 and 32 meters it rebooted the Flipper (one run each). While it scans with 2 meters 35.4 KB stay free, the same with Module on Internal, Auto and External and no module attached. With the APDU and text at their real length (2026-12-23, launched from the Apps menu after a reboot, Module Auto, synthetic meters with 125 characters of text and 50 bytes of APDU on average): a row takes 144 bytes plus its data and 8 more, against 420; the image is 1.3 KB larger. Free in the main menu: 18.2 KB with 16 meters (18.1 for the build before), 15.7 KB with 24, 13.2 KB with 32 (11.5 before). In an RPC session with the screen shown the lowest was 4.9 KB with 16 meters and 2.3 KB with 24 (3 of 3 runs each survived); with 32 one run survived with 80 bytes left and the other rebooted. With the worker and the Scan and Detail screens created when needed (2026-12-24, same method and lists, free read with the CLI open): the image is 0.7 KB larger, 6.2–6.6 KB more stay free in the main menu until Scan is opened, about 1.1 KB more while it scans. With 32 meters 19.4–19.7 KB are free in the menu and 14.3–14.5 KB while it scans (13.1–13.2 and 13.3–13.5 for the build before); the lowest in an RPC session with the screen shown was 6.1 KB in the menu and 1.1 KB while it scans, 6 of 6 runs survived each, against 0 of 4 in the menu for the build before. With the `meters.csv` load buffers counted as free (2026-12-24, Apps menu with the CLI open, Module Auto, 32 meters with the longest text and APDU): 29–31 rows load, 26 for the build before (3 runs each); the RPC numbers with 32 meters are the same. Copy `apps_data/wmbuster` off the card before such a run with 24 meters or more: the exFAT folder of the app was damaged after an earlier reboot. The firmware matters: 1.10.0 used 81–83 KB when it was released and 101 KB on this one, so always measure the old build again next to the new one.

## 1. Static (no Flipper needed)

After `scripts/ufbt`:

```sh
scripts/ram static [--top N]
```

It prints the sections the loader puts in RAM, `sizeof` of `WmbusApp`, `WmbusMeter` and `DetailModel`, and the biggest static buffers. A field in `WmbusMeter` costs its size once per meter in the list, 32 times with a full table. The APDU and text are not in it: they take their real length, up to 280 bytes, plus 8 bytes of heap header per block. The rows are not part of `sizeof(WmbusApp)`, so compare `scripts/ram device` runs with the same `meters.csv`. A new row, or a larger block for the text of one, is taken from the heap only while `METER_TABLE_HEAP_RESERVE` stays free (`meter_table.h`): raise it if the app gains a large allocation after launch. While `meters.csv` is loaded, the open file and its buffers count as free (`meter_table_held`, at most 2 KB), so up to that much of the reserve is in use until they are given back; keep that limit in step with the buffers in `wmbus_meters_load`. What is created only when needed (the worker, the Scan and Detail screens) is set aside on top by `wmbus_app_pending_heap` (`wmbus_app.c`) until it exists: add a new one there, and check the heap before creating it as `wmbus_scan_view_open` does. With Module on Auto or External, `wmbus_radio_pending_heap` (`wmbus_radio.c`) sets aside another 6.5 KB until the external CC1101's plugin is loaded, so compare runs with the same Module setting too.

To compare with the code before your change, run `git stash`, then `scripts/ufbt && scripts/ram static`, then `git stash pop`, and rebuild.

## 2. On the Flipper

Ask the owner first (the `build` skill: only the owner has the Flipper). The port must be free: qFlipper, lab.flipper.net and `scripts/ufbt cli` hold it.

```sh
scripts/ufbt launch           # install the build to test
scripts/ram device --reboot   # clean minimum; omit to skip the reboot
```

It closes the app, reads `free`, opens the `.fap` with `loader open`, reads `free` again and closes the app (`--keep-open` leaves it running). It finds the `.fap` under `/ext/apps/<fap_category>/`, one folder deep included; `--app PATH` overrides that. `--min-free KB` exits 1 when less heap stays free while the app runs.

- Compare builds only with the same launch method and in the same session: free heap with the app closed varies by 10 KB or more (for example while qFlipper is connected), and by 30 KB from one reboot to the next on 2026-12-23. Compare "free, app open", not "app uses".
- Stacks are heap too. `top` in the Flipper CLI (`scripts/ufbt cli`) shows each thread's size and the least it had left ("Stack Min"); open every screen first. The app thread peaked at 1.4 KB of its 4 KB (`stack_size` in `application.fam`).
- A low "lowest since boot" number together with normal running numbers means the load itself ran short.
- `scripts/ufbt launch` installs to `/ext/apps/<fap_category>/`. If the owner keeps the app elsewhere (for example in `Sensors/`), don't leave a second copy behind: ask which one to keep.

## 3. Cutting

Look first for buffers that are written but never read, copies made only to stage data, buffers needed only while a scene is open or a file is read (allocate them then), and per-meter fields that can be narrower. After a cut, measure again and give before and after numbers in the commit message.
