---
name: ram-check
description: Measure the app's RAM use from the build (scripts/ram static) and on a Flipper (scripts/flipper worst-case, scripts/ram device), compare before and after a change, and find what to cut. Use when a change adds per-meter fields, static buffers or tables, before you set a memory threshold, before a release, or when the app crashes, reboots the Flipper or reports out of memory on launch.
---

# RAM check

The loader puts the whole `.fap` image (code, rodata, data, bss) into the heap, and `WmbusApp` and the meter rows (allocated one per meter, up to 32, each with a block per kept telegram: `meter_table.c`) come on top. The drivers are not in the image: a pack is loaded while a meter's page is open or an export runs (`driver_packs.c`), and that is the tightest moment. A launch that runs out of memory reboots the Flipper, as the first 1.10.0 build did.

Last measured (feat/driver-plugins, 2026-12-28, Unleashed unlshd-098, `worst-case`, 32 meters, at least 3 runs per value, none failed; main 0bd9f8e in brackets):

- Free: 57.5 KB in the menu (19.7), 51.5 KB on Scan (14.8), Module Internal; the same within 0.4 KB with External.
- Lowest with the screen on RPC: on Scan 38.2 KB (1.5), during exports 18.1 KB (2.4), on the pages of 7 meters 16.5 KB, in Keys 39.4 KB. With External and `--port-closed`: 38.4, 18.2 (2.6) and 17.5 KB.
- Every meter with two telegrams of 251 bytes: 43.4 KB in the menu, 37.7 KB on Scan; lowest on Scan 24.6 KB, exports 4.3 KB, pages 3.4 KB (12 of 12 runs).
- Scan opened with the screen on RPC already: 10 of 10. External receiving with the port closed, 40 times page and back: 54.0 KB on Scan and 36.3 to 40.7 KB on a page, free heap the same to the byte after each, lowest 32.2 KB.
- The peak of loading a pack is 17 to 22.4 KB, for 71 to 87 ms; loaded it holds 13.6 to 18.1 KB.

After fix/decode-batch (2026-12-29, 3 runs per value, none failed; main a438394 in brackets): lowest with the screen on RPC 16.8 KB during exports (17.2), 15.2 to 16.3 KB on the pages of 7 meters (16.6). The peak of loading bmeters is 22944 bytes, of misc 21688.

After feat/drivers-log-parts (2026-12-29, 3 runs per value, none failed; main ad538f1 in brackets): lowest with the screen on RPC 16.0 to 16.4 KB during exports (16.4 to 16.8), 15.4 KB on the pages of 7 meters (15.8 to 16.0). The peak of loading bmeters is 22920 bytes (22944), of misc 22664 (21696): 376 bytes are left under `PACK_HEAP` for misc, 120 for bmeters.

After feat/water-history (2026-12-29, 3 runs per value, none failed unless noted; main 4537afa in brackets): the image is 5.4 KB larger. Free 49.8 KB in the menu (55.8), 43.9 KB on Scan (50.1); lowest with the screen on RPC 9.4 to 9.6 KB during exports (16.1 to 16.3), 8.6 KB on the pages of 7 meters (15.4 to 15.7), all with a build 0.7 KB larger than the final one; 9.3 KB on the history pages of 7 of 32 pinned meters with the final one. The peak of loading bmeters is 23600 bytes, of misc 23232. Every meter with two telegrams of 251 bytes: the pages say `Driver: no memory` on both builds (lowest 16.6 KB, main 21.9), exports work (19.2 KB with reception stopped, main 2.2 to 2.5 KB). History page: 0.13 s for 31 short telegrams, 0.51 to 0.56 s for the longest; 1.1 KB of the app's 3 KB stack was left.

After fix/bmeters-decoders (2026-12-30, 3 runs per value, none failed; main 03ae2b5 in brackets): lowest with the screen on RPC 8.9 to 9.0 KB on the pages of 7 meters (9.3 to 9.7), 9.8 to 9.9 KB during exports (10.2 to 10.3). The peak of loading bmeters is 24056 bytes (23592), so `PACK_HEAP` went from 24064 to 24320; its code is 12198 bytes, 90 under `PACK_BLOCK`.

Earlier measurements: after 1.12.0 (2026-12-21, Unleashed unlshd-098, no reboot) about 122 KB free with the app closed, the app uses about 98 KB, and 23–24 KB stay free while it scans. With separate timing for clear and encrypted telegrams (2026-12-22, same firmware): 20 KB free after 14 minutes of scanning, 16 meters in the list. With the inner address and the chunked log (2026-12-23, `--reboot`): the app uses 105 KB and 23.4 KB stay free, against 99 and 24.6 KB for the build before; 22 KB free while it scans with the log on, 4 meters in the list. With rows allocated per meter and the drivers added after 1.14.0 (2026-12-23, `--reboot`, two runs each, 22 meters loaded): 23 KB stay free while the app runs, as in 1.14.0; 31.9 KB right after clearing the meter list; 21.6 KB while it scans with the log on, 24 meters. With the external CC1101 plugin loaded on demand and the driver ids gone (2026-12-23, launched from the Apps menu, Module Auto, 16 meters): 18 KB free, against 10.4 KB for the build before. An RPC session with the screen shown (qFlipper, lab.flipper.net) takes about 14 KB more: with 16 meters it left 4.3 KB (6 of 6 runs survived), with 24 and 32 meters it rebooted the Flipper (one run each). While it scans with 2 meters 35.4 KB stay free, the same with Module on Internal, Auto and External and no module attached. With the APDU and text at their real length (2026-12-23, launched from the Apps menu after a reboot, Module Auto, synthetic meters with 125 characters of text and 50 bytes of APDU on average): a row takes 144 bytes plus its data and 8 more, against 420; the image is 1.3 KB larger. Free in the main menu: 18.2 KB with 16 meters (18.1 for the build before), 15.7 KB with 24, 13.2 KB with 32 (11.5 before). In an RPC session with the screen shown the lowest was 4.9 KB with 16 meters and 2.3 KB with 24 (3 of 3 runs each survived); with 32 one run survived with 80 bytes left and the other rebooted. With the worker and the Scan and Detail screens created when needed (2026-12-24, same method and lists, free read with the CLI open): the image is 0.7 KB larger, 6.2–6.6 KB more stay free in the main menu until Scan is opened, about 1.1 KB more while it scans. With 32 meters 19.4–19.7 KB are free in the menu and 14.3–14.5 KB while it scans (13.1–13.2 and 13.3–13.5 for the build before); the lowest in an RPC session with the screen shown was 6.1 KB in the menu and 1.1 KB while it scans, 6 of 6 runs survived each, against 0 of 4 in the menu for the build before. With the `meters.csv` load buffers counted as free (2026-12-24, Apps menu with the CLI open, Module Auto, 32 meters with the longest text and APDU): 29–31 rows load, 26 for the build before (3 runs each); the RPC numbers with 32 meters are the same. Copy `apps_data/wmbuster` off the card before such a run with 24 meters or more: the exFAT folder of the app was damaged after an earlier reboot. The firmware matters: 1.10.0 used 81–83 KB when it was released and 101 KB on this one, so always measure the old build again next to the new one.

## 1. Static (no Flipper needed)

After `scripts/ufbt`:

```sh
scripts/ram static [--top N]
```

It prints the sections the loader puts in RAM, the same for each driver pack, `sizeof` of `WmbusApp`, `WmbusMeter` and `DetailModel`, and the biggest static buffers. A field in `WmbusMeter` costs its size once per meter in the list, 32 times with a full table. The telegrams are not in it: a row keeps the last one in clear and the last encrypted one at their real length, up to 256 bytes each, plus 8 bytes of heap header per block. The rows are not part of `sizeof(WmbusApp)`, so compare `scripts/ram device` runs with the same `meters.csv`. A new row, or a larger block for a telegram, is taken from the heap only while `METER_TABLE_HEAP_RESERVE` stays free (`meter_table.h`): raise it if the app gains a large allocation after launch. While `meters.csv` is loaded, the open file and its buffers count as free (`meter_table_held`, at most 2.6 KB), so up to that much of the reserve is in use until they are given back; keep that limit in step with the buffers in `wmbus_meters_load`. What is created only when needed (the worker, the Scan and Detail screens) is set aside on top by `wmbus_app_pending_heap` (`wmbus_app.c`) until it exists: add a new one there, and check the heap before creating it as `wmbus_scan_view_open` does. `driver_packs_pending_heap` does the same for a driver pack. `PACK_HEAP` and `PACK_BLOCK` (`driver_packs.c`) are the peak and the largest block of loading the largest pack: compare them with the pack sizes that `static` prints when a pack grows, and measure the peak again (its image is about 5 KB less). Scan and Detail share one block for their models, created with Scan and as large as the larger model, so going from one to the other takes nothing from the heap: with 32 meters and RPC, freeing one and allocating the other rebooted the Flipper. A field in `DetailModel` therefore costs its size on Scan too. Config, Keys, About and key entry exist only while they are open (`WMBUS_RARE_VIEW_HEAP`), and are not set aside. With Module on Auto or External, `wmbus_radio_pending_heap` (`wmbus_radio.c`) sets aside another 6.5 KB until the external CC1101's plugin is loaded, so compare runs with the same Module setting too. Loading it takes 9.2 KB at the peak, for about 0.1 s, against 6.2 KB afterwards.

To compare with another version, build it beside the project; `.ufbt/build/` and `dist/` stay as they are. `<ref>` is a commit or branch, `W` a new directory, about 9 MB, which you delete afterwards (in a session with a scratchpad, write `mktemp -d <scratchpad>/build.XXXX` in the first line instead). Shell variables don't survive between Bash calls, so run this in one:

```sh
R="$PWD"; W="$(mktemp -d)"; mkdir "$W/src" "$W/ufbt"; echo "$W"
git archive <ref> | tar -x -C "$W/src"
ln -s "$R/.ufbt/current" "$R/.ufbt/toolchain" "$W/ufbt/"
(cd "$W/src" && UFBT_HOME="$W/ufbt" "$R/.ufbt/venv/bin/ufbt")   # -> $W/src/dist/wmbuster.fap
scripts/ram static --elf "$W/ufbt/build/wmbuster_d.elf"
```

For a build with changes of its own, such as one with extra logging, edit the files in `$W/src` after the second line.

## 2. On the Flipper

Ask the owner first (the `build` skill: only the owner has the Flipper). The port must be free: qFlipper, lab.flipper.net, the Sidefin panel and `scripts/ufbt cli` hold it.

### The worst case

```sh
scripts/flipper worst-case --fap dist/wmbuster.fap --runs 3 --do export
```

One run takes about 50 s, and the snapshot and restore 15 s more: reboot, synthetic meters (32; `--meters N`) in mode S1, launch from the Apps menu, open and leave Scan so that reception goes on, then an RPC session with the screen shown, as qFlipper and lab.flipper.net open it. `--do export` or `--do keys` opens that screen three times in the session (`--times N`), `--do detail` the page of the next meter each time (`--times 7` goes through all makes of the synthetic list). It takes a snapshot of the owner's files first and restores them afterwards, also after an error, a crash or Ctrl-C. Exit code 1 when a run failed. For several runs use `run_in_background`; if it is killed all the same, `scripts/flipper restore` puts the files back.

- It prints free heap, the largest block and the lowest value since boot. The lowest "with the screen on RPC" is the number that counts: at 0 the Flipper reboots, and the run says so with the text of the crash popup.
- A run that rebooted or stopped names its step (`at step "export 2 of 3"`) and the last heap reading before it. Over RPC there is no CLI, so for a step there the reading is from before the session.
- With `--do` it says after the session whether the reception (`WmbusWorker`) is `running` or `stopped`. Neither is a failure: Keys and Export stop it when memory is short.
- `--reopen-scan` opens Scan once more after the RPC session is closed, as a user does who unplugs qFlipper, looks at the screen and goes back to the menu. The run fails if Scan is not there ("Not enough memory"). The look is an RPC session on top of Scan, tighter than the case itself: a reboot at step "looking at Scan over RPC" comes after Scan was opened and says nothing about Scan without USB.
- Run the build to test and `main` (section 1 says how to build it) one after the other with the same options. Three runs each are the least: one run proves nothing.
- By default it opens Scan with the serial port open, and then the app never loads the external CC1101's plugin (Scan shows `INT`): such a run says nothing about the module. `--port-closed` opens Scan with the port closed for 3 s, as without a computer, so the plugin loads if a module is attached (`--module Auto` or `External`), and opening the port again makes the app give it back on Scan; without `--on-scan` the run leaves Scan after that. The worker does that 5–7 ms after DTR rises; the CLI shell takes its memory after 34 ms and the RPC session after 190 ms at the earliest, 360 ms with qFlipper (2026-12-25, unlshd-098).
- It opens Scan before the RPC session, so it does not show whether Scan still opens with the screen already on RPC ("Not enough memory" if not). For that: `synthetic N`, `launch --reboot`, `key menu:scan:ok`, `screen`. With 32 meters a build sits right at the limit: 200 B of image made it 4 of 10 against 10 of 10, so do ten runs. With a second between the RPC start and OK, 32 meters opened on no build before the driver packs, and 10 of 10 with them (2026-12-28).
- `--on-scan` opens the RPC session on Scan instead of the main menu, about 1 KB tighter: with 32 meters 1.15.0 rebooted in nearly every run, with the internal radio too, so run `--module Internal` next to it. A rare reboot there comes from a split heap; 15 runs do not show how rare.
- `--keep` leaves the app open in that state for more steps, such as `scripts/flipper clear-meters`; then `scripts/flipper restore`.
- 1.15.0 (8aafd80), 2026-12-26, unlshd-098, 32 meters, Module Auto, `--do export` and `--do keys`: 17.6–18.0 KB free in the menu, 12.7–13.1 KB on Scan, 13.7–14.0 KB back in the menu, lowest 480–792 B; 5 of 6 runs ok, one rebooted at "opening RPC" before Keys was opened. With `--reopen-scan` 4 of 4 rebooted in the look at Scan over RPC. `--port-closed --module External`: 22 meters 3 of 3, lowest 3.7–3.8 KB; 32 meters 3 of 3, lowest 456–720 B.

What the USB side takes, which no build can change: the CLI 6 KB and 4 KB more while a command runs, which must be one block (its thread stack: the CLI rebooted the Flipper with 9.3 KB free and a largest block of 3.9 KB), so every reading here is about 10 KB lower than without USB; an RPC session 14 KB; the screen on top of it 3 KB.

A phone over Bluetooth is not covered by `worst-case`, and is milder: the RPC session with the screen takes the same 13 KB, but the CLI is not there. 32 meters on Scan, port closed (2026-12-27, 1.15.2, unlshd-098): lowest 6.4–6.7 KB with External, whose driver stays loaded, 12.6–12.9 KB with Internal; 4.6–5.2 KB when the phone was connected before the app started.

### `scripts/ram device`

```sh
scripts/flipper snapshot                    # the app rewrites its files when it closes
scripts/flipper install dist/wmbuster.fap   # the build to test
scripts/ram device --reboot                 # clean minimum; omit to skip the reboot
scripts/flipper restore
```

Quick, for one number per build. It starts the app with `loader open`, which leaves 11.5 KB more than the Apps menu a user goes through, and uses the meters on the card, so it says nothing about the worst case. It closes the app, reads `free`, opens the `.fap`, reads `free` again and closes the app (`--keep-open` leaves it running). It finds the `.fap` under `/ext/apps/<fap_category>/`, one folder deep included; `--app PATH` overrides that. `--min-free KB` exits 1 when less heap stays free while the app runs.

- Compare builds only with the same launch method and in the same session. Compare "free, app open", not "app uses": free heap with the app closed varies by up to 35 KB from one reboot to the next, because the desktop shows another animation each time; it is freed when an app opens.
- Stacks are heap too. `scripts/flipper cli top 0` shows each thread's size and the least it had left ("Stack Min"); open every screen first. The app thread peaked at 1.9 KB of its 3 KB (`stack_size` in `application.fam`), the worker, which no longer runs drivers, at 0.5 KB of its 2.5 KB (`WORKER_STACK`), 2026-12-28.
- A low "lowest since boot" number together with normal running numbers means the load itself ran short.
- `scripts/ufbt launch` installs to `/ext/apps/<fap_category>/`. If the owner keeps the app elsewhere (for example in `Sensors/`), it leaves a second copy; `scripts/flipper install` replaces the installed one.

## 3. Cutting

Look first for buffers that are written but never read, copies made only to stage data, buffers needed only while a scene is open or a file is read (allocate them then), and per-meter fields that can be narrower. After a cut, measure again and give before and after numbers in the commit message.
