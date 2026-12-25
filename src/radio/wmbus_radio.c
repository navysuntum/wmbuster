#include "wmbus_radio.h"
/* Loads and unloads the external CC1101's driver and switches the GPIO 5 V
 * rail. Modeled on ProtoPirate's radio_device_loader. */

#include <applications/drivers/subghz/cc1101_ext/cc1101_ext_interconnect.h>
#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_power.h>
#include <furi_hal_usb_cdc.h>

#define TAG "WmbusRadio"

/* The plugin holds 6.2 KB while loaded, and takes 9.2 KB at the peak of
 * loading (measured on unlshd-098). When a section of it finds no block, the
 * firmware's loader gives up by itself; the margin is for the small
 * allocations between them, which reboot the Flipper instead. */
#define PLUGIN_HEAP      (6 * 1024 + 512)
#define PLUGIN_LOAD_PEAK (9 * 1024 + 256)
#define LOAD_HEAP_MARGIN 1536
/* A command on the USB CLI starts a thread with a 4 KB stack in one block. */
#define CLI_COMMAND_HEAP (4 * 1024 + 512)

/* Read by the worker thread, written only while that is stopped. */
static bool s_loaded = false;

/* Only release the OTG rail if we were the one who enabled it. */
static bool s_otg_owned = false;

static void otg_power_on(void) {
    if(furi_hal_power_is_otg_enabled()) return;
    uint8_t tries = 0;
    while(!furi_hal_power_is_otg_enabled() && tries++ < 5) {
        furi_hal_power_enable_otg();
        furi_delay_ms(10);
    }
    s_otg_owned = furi_hal_power_is_otg_enabled();
}

static void otg_power_off(void) {
    if(s_otg_owned && furi_hal_power_is_otg_enabled()) furi_hal_power_disable_otg();
    s_otg_owned = false;
}

static void unload(void) {
    subghz_devices_deinit();
    s_loaded = false;
    otg_power_off();
}

/* Whether a program on a computer has the Flipper's serial port open. */
static bool usb_port_open(void) {
    return furi_hal_cdc_get_ctrl_line_state(0) & CdcCtrlLineDTR;
}

/* While the port is open, a CLI command may start or end at any moment of the
 * loading, and one that finds no block for its stack reboots the Flipper. So
 * all of it must fit one block: in a heap in pieces, the plugin can take the
 * place a command has just left. */
static bool plugin_fits(void) {
    const size_t need = PLUGIN_LOAD_PEAK + LOAD_HEAP_MARGIN;
    if(usb_port_open()) return memmgr_heap_get_max_free_block() >= need + CLI_COMMAND_HEAP;
    return memmgr_get_free_heap() >= need;
}

const SubGhzDevice* wmbus_radio_open_external(WmbusModuleSetting module) {
    if(module == WmbusModuleInternal) return NULL;
    if(!plugin_fits()) {
        FURI_LOG_E(TAG, "no memory for the external CC1101 plugin, using internal");
        return NULL;
    }

    subghz_devices_init();
    s_loaded = true;
    const SubGhzDevice* dev = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_EXT_NAME);
    if(!dev) {
        FURI_LOG_E(TAG, "external CC1101 plugin missing, using internal");
        unload();
        return NULL;
    }
    otg_power_on();
    if(!subghz_devices_is_connect(dev)) {
        FURI_LOG_I(TAG, "no external CC1101, using internal");
        unload();
        return NULL;
    }
    FURI_LOG_I(TAG, "external CC1101 detected");
    subghz_devices_begin(dev);
    return dev;
}

void wmbus_radio_close_external(const SubGhzDevice* dev) {
    if(!dev) return;
    subghz_devices_end(dev);
    unload();
}

size_t wmbus_radio_pending_heap(WmbusModuleSetting module) {
    return (module == WmbusModuleInternal || s_loaded) ? 0 : PLUGIN_HEAP;
}
