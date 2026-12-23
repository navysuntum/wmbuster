#pragma once
/* The external CC1101 module on the GPIO header: its driver, a firmware
 * plugin on the SD card that `subghz_devices_init` loads into the heap, and
 * the 5 V rail. Both are held only while the module is in use. The internal
 * CC1101 needs neither: the worker drives it with furi_hal_subghz. */

#include <lib/subghz/devices/devices.h>
#include "../app/wmbus_app_i.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Open the external module, powered and ready for a preset. NULL means use
 * the internal radio: `module` is Internal, no module answers (Auto and
 * External alike), or the heap is too short for the plugin; then nothing
 * stays loaded. Not from the worker thread: loading needs more stack. */
const SubGhzDevice* wmbus_radio_open_external(WmbusModuleSetting module);

/* Power the module off and unload the plugin. NULL does nothing. */
void wmbus_radio_close_external(const SubGhzDevice* dev);

/* Heap that opening `module` would still take, 0 once it is open. */
size_t wmbus_radio_pending_heap(WmbusModuleSetting module);

#ifdef __cplusplus
}
#endif
