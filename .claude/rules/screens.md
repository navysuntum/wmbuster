---
paths:
  - "src/ui/**"
  - "src/app/wmbus_app.c"
---

# Screens

- `scripts/flipper` knows a screen by its texts: menu rows, footer buttons, popup titles (`app_screen` in `scripts/flipper_screen.py`). Change them there together with the screen; it refuses to press keys on a screen it does not know.
