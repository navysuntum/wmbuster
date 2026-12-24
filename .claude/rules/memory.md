---
paths:
  - "src/app/**"
  - "src/ui/**"
  - "src/radio/**"
---

# Memory thresholds

- Measure before you set a threshold: a margin, a reserve or any "enough heap" check goes into the code only after a run of `scripts/flipper worst-case` (the `ram-check` skill) with it, next to the same run on `main`. Numbers in the commit message. Why: Export's margins of 1536 and then 768 bytes were chosen without a measurement, and both were wrong (owner, 2026-12-24).
- That needs the Flipper, so the owner's permission. Without it, say that the threshold is not measured and don't commit it.
