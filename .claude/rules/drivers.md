---
paths:
  - "src/drivers/**"
---

# Meter drivers

- Follow `CONTRIBUTING.md` § "Adding a meter driver" (file, registration, test, docs).
- `wmbus_engine_registry[]` in `src/drivers/engine/registry.c` is first-match-wins: specific (M, V, T) rows go before brand-wide wildcards, or the wildcard swallows the meter.
- Custom decoder output is read by the detail canvas: line 1 is the title, then `Label  Value` lines with labels ≤ 11 and values ≤ 19 characters; longer text is truncated on screen.
- Cite the wmbusmeters `src/driver_*.cc` or `drivers/src/*.xmq` the byte layout comes from in a comment, so a decode can be checked against upstream.
- A driver that ports a wmbusmeters driver is mapped in `UPSTREAM_TO_OURS` in `scripts/gen_registry_vectors.py`, and `tests/registry_vectors.h` is regenerated, so `tests/test_registry.c` routes its upstream telegrams through the real registry. Before reordering the registry or changing MVT rows, run the script with `--audit`; `--mvt` prints the missing rows as C to paste.
- Correctness over coverage: a mis-decoded field on a real meter is worse than an extra MVT row or falling back to the generic OMS walker.
