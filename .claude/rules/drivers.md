---
paths:
  - "src/drivers/**"
---

# Meter drivers

- Follow `CONTRIBUTING.md` § "Adding a meter driver" (file, registration, test, docs).
- `src/drivers/packs/registry_list.h` is the one list of drivers and is first-match-wins: specific (M, V, T) rows go before brand-wide wildcards, or the wildcard swallows the meter.
- Custom decoder output is read by the detail canvas: line 1 is the title, then `Label  Value` lines with labels ≤ 11 and values ≤ 19 characters; longer text is truncated on screen.
- Cite the wmbusmeters `src/driver_*.cc` or `drivers/src/*.xmq` the byte layout comes from in a comment, so a decode can be checked against upstream.
- A driver that ports a wmbusmeters driver is mapped in `UPSTREAM_TO_OURS` in `scripts/gen_registry_vectors.py`, and `tests/registry_vectors.h` is regenerated, so `tests/test_registry.c` routes its upstream telegrams through the real registry. Before reordering the registry or changing MVT rows, run the script with `--audit`; `--mvt` prints the missing rows as C to paste.
- A manufacturer code is in exactly one driver pack (`src/drivers/packs/route.c`), and all its drivers, wildcards included, are in that pack: only that one is asked. A driver whose MVT rows name makes of two packs is listed with `DRV2`. `tests/test_packs.c` checks it.
- A pack must not need anything from the app: ufbt only warns about a missing function in a plugin, and the page then says `Driver: not on SD`. `scripts/check_packs.py` (part of `make -C tests check`) links each one.
- Raise `WMBUS_DRIVER_API_VERSION` with any change of `WmbusDriverApi` or of a struct it takes (`WmbusLinkFrame`, `WmbusDecodeCtx`): packs from an older version may still be on the card.
- After a pack grew, compare `scripts/ram static` with `PACK_HEAP` and `PACK_BLOCK` in `src/app/driver_packs.c`; past them, measure again (the `ram-check` skill).
- Correctness over coverage: a mis-decoded field on a real meter is worse than an extra MVT row or falling back to the generic OMS walker.
