---
paths:
  - "tests/**"
---

# Host tests

- Each test binary defines its own `wmbus_engine_registry[]` instead of linking `src/drivers/engine/registry.c`, and has its own `*_SRC` list in `tests/Makefile`. A driver under test goes into both.
- A new test binary also goes into the `check` and `clean` targets and into `.gitignore`.
- Never weaken an assertion, delete a test or change an expected value just to make a change pass. If a test is wrong, say so and ask the owner.
- Telegrams are public wmbusmeters reference telegrams or synthetic frames only.
