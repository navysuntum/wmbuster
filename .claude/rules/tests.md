---
paths:
  - "tests/**"
---

# Host tests

- Each test binary defines its own `wmbus_engine_registry[]` instead of linking `src/drivers/engine/registry.c`, and has its own `*_SRC` list in `tests/Makefile`. A driver under test goes into both. Exception: `test_registry` links the real `registry.c` (made from `src/drivers/packs/registry_list.h`) and every driver, because the registry itself (row order, MVT rows) is what it tests (owner, 2026-12-20).
- `tests/registry_vectors.h` is generated: change `scripts/gen_registry_vectors.py` and regenerate, never edit the header. A `KNOWN_GAPS` entry needs a reason; adding one to make a failing telegram pass is weakening the test.
- A new test binary `test_x` needs `test_x.c`, its rule in `tests/Makefile` and a line in `.gitignore`. `check`, `clean` and the dependency on all headers take every `test_*.c` by themselves. Its recipe names the `*_SRC` list, never `$^`, which holds the headers too.
- Never weaken an assertion, delete a test or change an expected value just to make a change pass. If a test is wrong, say so and ask the owner.
- Telegrams are public wmbusmeters reference telegrams or synthetic frames only.
