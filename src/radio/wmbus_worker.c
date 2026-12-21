#include "wmbus_worker.h"
#include "wmbus_radio.h"
#include "wmbus_slicer.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_subghz.h>
#include <furi_hal_light.h>
#include <furi_hal_resources.h>
#include <lib/subghz/devices/devices.h>
#include <lib/subghz/devices/preset.h>

/* CC1101 register presets.
 *
 * Two configs are sufficient: one for the 100 kbps band where T1, C1
 * and combined T+C all share the chip-level sync word 0x543D, and one
 * for the 32.768 kbps Manchester S-mode at 868.3 MHz. Values derived
 * from TI SWRA522 cross-checked against rtl-wmbus / wmbusmeters.
 *
 * Infinite-length RX is used so the slicer (wmbus_slicer.c) can run in
 * software. In this mode the chip never goes back to sync search by
 * itself, so the worker restarts RX after every frame and every stream
 * the slicer gives up on. */
static const uint8_t k_preset_ct[] = {
    0x06, 0x00,                 /* PKTLEN  = 0    (infinite, slicer handles)   */
    0x07, 0x00,                 /* PKTCTRL1: no addr check                     */
    0x08, 0x02,                 /* PKTCTRL0: infinite, no whitening            */
    0x0B, 0x06, 0x0C, 0x00,     /* FSCTRL                                       */
    0x10, 0x5B, 0x11, 0xF8,     /* MDMCFG4/3 — 99.97 kBaud                     */
    0x12, 0x06,                 /* MDMCFG2: 2-FSK, 16/16 sync, no Manchester   */
    0x13, 0x22, 0x14, 0xF8,     /* MDMCFG1/0                                    */
    0x15, 0x44,                 /* DEVIATN: ±50 kHz                            */
    0x17, 0x00,                 /* MCSM1: stay in RX after packet              */
    0x18, 0x18,                 /* MCSM0: PO_TIMEOUT, auto-cal idle->rx        */
    0x19, 0x16, 0x1A, 0x6C,     /* FOCCFG / BSCFG                              */
    0x1B, 0x43, 0x1C, 0x40, 0x1D, 0x91,
    0x21, 0x56, 0x22, 0x10,
    0x23, 0xE9, 0x24, 0x2A, 0x25, 0x00, 0x26, 0x1F,
    0x2C, 0x81, 0x2D, 0x35, 0x2E, 0x09,
    0x04, 0x54, 0x05, 0x3D,     /* SYNC1:SYNC0 = 0x543D                        */
    0x00, 0x00,
    0xC0, 0,0,0,0,0,0,0,
};

/* S1 — Manchester encoded, 32.768 kchip/s (16.384 kbit/s of data). */
static const uint8_t k_preset_s1[] = {
    0x06, 0x00, 0x07, 0x00, 0x08, 0x02,
    0x0B, 0x06, 0x0C, 0x00,
    0x10, 0x6A, 0x11, 0x4A,     /* MDMCFG4/3 — 32.73 kBaud                     */
    0x12, 0x06, 0x13, 0x22, 0x14, 0xF8,
    0x15, 0x50,
    0x17, 0x00, 0x18, 0x18,
    0x19, 0x16, 0x1A, 0x6C,
    0x1B, 0x43, 0x1C, 0x40, 0x1D, 0x91,
    0x21, 0x56, 0x22, 0x10,
    0x23, 0xE9, 0x24, 0x2A, 0x25, 0x00, 0x26, 0x1F,
    0x2C, 0x81, 0x2D, 0x35, 0x2E, 0x09,
    0x04, 0x76, 0x05, 0x96,
    0x00, 0x00,
    0xC0, 0,0,0,0,0,0,0,
};

/* RX-FIFO hooks. Weak defaults for host builds; wmbus_hal_rx.c overrides
 * them on-device. `external` picks the SPI handle. drain sets *restarted
 * when the FIFO overflowed and RX was restarted: the stream read so far is
 * broken. rearm drops the FIFO and starts a new sync search. */
__attribute__((weak)) size_t
    wmbus_hal_rx_drain(uint8_t* dst, size_t cap, bool external, bool* restarted) {
    (void)dst; (void)cap; (void)external;
    *restarted = false;
    return 0;
}
__attribute__((weak)) void wmbus_hal_rx_rearm(bool external) { (void)external; }

struct WmbusWorker {
    WmbusApp*       app;
    FuriThread*     thread;
    volatile bool   running;
    WmbusMode       mode;
    bool            is_external;  /* set at thread start after radio probe */

    WmbusSlicer     slicer;
};

_Static_assert(WMBUS_SLICER_FRAME_MAX == WMBUS_MAX_FRAME, "slicer frame size");

bool wmbus_worker_is_external(const WmbusWorker* w) {
    return w ? w->is_external : false;
}

static int32_t worker_thread(void* ctx);

static const uint8_t* preset_for(WmbusMode m) {
    return (m == WmbusModeS1) ? k_preset_s1 : k_preset_ct;
}

static uint32_t freq_for_mode(WmbusMode m) {
    return (m == WmbusModeS1) ? 868300000 : 868950000;
}

WmbusWorker* wmbus_worker_alloc(WmbusApp* app) {
    WmbusWorker* w = malloc(sizeof(WmbusWorker));
    memset(w, 0, sizeof(*w));
    w->app = app;
    w->thread = furi_thread_alloc_ex("WmbusWorker", 3072, worker_thread, w);
    furi_thread_set_priority(w->thread, FuriThreadPriorityLow);
    return w;
}

void wmbus_worker_free(WmbusWorker* w) {
    if(!w) return;
    wmbus_worker_stop(w);
    furi_thread_free(w->thread);
    free(w);
}

void wmbus_worker_start(WmbusWorker* w, WmbusMode mode) {
    if(w->running) return;
    w->mode = mode;
    w->running = true;
    furi_thread_start(w->thread);
}

void wmbus_worker_stop(WmbusWorker* w) {
    if(!w->running) return;
    w->running = false;
    furi_thread_join(w->thread);
}

bool wmbus_worker_is_running(const WmbusWorker* w) { return w->running; }

static int32_t worker_thread(void* ctx) {
    WmbusWorker* w = (WmbusWorker*)ctx;
    wmbus_slicer_init(&w->slicer, w->mode);

    /* wmbus_radio_select handles Auto / Internal / External:
     *   Auto     – probes external CC1101 via SPI, uses it when present.
     *   Internal – always internal.
     *   External – attempts external, falls back to internal if absent.
     * The result tells us which radio is active for the rest of the
     * session (RSSI reads, FIFO drains, teardown). */
    const SubGhzDevice* dev =
        wmbus_radio_select(NULL, w->app->settings.module);
    bool is_external = dev && wmbus_radio_is_external(dev);
    w->is_external = is_external;

    uint32_t f = w->app->settings.freq_hz;
    if(f < 868000000 || f > 869500000) f = freq_for_mode(w->mode);

    if(is_external) {
        subghz_devices_reset(dev);
        subghz_devices_idle(dev);
        subghz_devices_load_preset(
            dev, FuriHalSubGhzPresetCustom, (uint8_t*)preset_for(w->mode));
        subghz_devices_set_frequency(dev, f);
        subghz_devices_flush_rx(dev);
        subghz_devices_set_rx(dev);
    } else {
        if(dev && !is_external) { wmbus_radio_release(dev); dev = NULL; }
        furi_hal_subghz_reset();
        furi_hal_subghz_load_custom_preset((uint8_t*)preset_for(w->mode));
        furi_hal_subghz_set_frequency_and_path(f);
        furi_hal_subghz_flush_rx();
        furi_hal_subghz_rx();
    }

    uint32_t idle_ticks = 0;
    while(w->running) {
        furi_delay_tick(1);

        int8_t rssi = (int8_t)(is_external ? subghz_devices_get_rssi(dev)
                                           : furi_hal_subghz_get_rssi());

        uint8_t buf[64];
        bool restarted = false;
        size_t got = wmbus_hal_rx_drain(buf, sizeof(buf), is_external, &restarted);
        if(restarted) wmbus_slicer_reset(&w->slicer);

        if(got > 0) {
            idle_ticks = 0;
            WmbusSliceResult r = wmbus_slicer_push(&w->slicer, buf, got);
            /* Before the frame is handled: decoding and the SD log take
             * long enough to miss the next meter. */
            if(r != WmbusSliceMore) wmbus_hal_rx_rearm(is_external);
            if(r == WmbusSliceFrame)
                wmbus_app_on_telegram(w->app, w->slicer.payload, w->slicer.payload_len, rssi);
        } else {
            furi_delay_ms(2);
            if(wmbus_slicer_busy(&w->slicer) && ++idle_ticks > 20) {
                wmbus_slicer_reset(&w->slicer);
                wmbus_hal_rx_rearm(is_external);
                idle_ticks = 0;
            }
        }
    }

    if(is_external) {
        subghz_devices_idle(dev);
        subghz_devices_sleep(dev);
        wmbus_radio_release(dev);
    } else {
        furi_hal_subghz_idle();
        furi_hal_subghz_sleep();
    }
    return 0;
}

