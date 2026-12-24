#pragma once
/*
 * SubGHz reception worker.
 *
 * Configures the CC1101 for the chosen wM-Bus mode, captures bit-level
 * data, performs sync detection + 3-of-6 / Manchester decoding + CRC
 * verification, and hands off Format A/B link frames to the app.
 *
 * Implementation strategy (see wmbus_worker.c):
 *   - Use furi_hal_subghz with a fully custom register preset.
 *   - Configure CC1101 sync word + infinite packet length.
 *   - Read RXFIFO bytes from a thread; feed them through the codec.
 *   - All heavy work happens off the GUI thread.
 */

#include <stdint.h>
#include <stddef.h>
#include "../app/wmbus_app_i.h"

/* Exists only while the app receives (wmbus_scanning_start / _stop): its
 * thread stack is heap. free stops it first. */
WmbusWorker* wmbus_worker_alloc(WmbusApp* app);
void         wmbus_worker_free(WmbusWorker* w);

/* Heap that wmbus_worker_alloc takes. */
size_t wmbus_worker_heap(void);

void wmbus_worker_start(WmbusWorker* w, WmbusMode mode);
void wmbus_worker_stop(WmbusWorker* w);

/* Returns true when the worker is currently using the external CC1101;
 * false for NULL. */
bool wmbus_worker_is_external(const WmbusWorker* w);
