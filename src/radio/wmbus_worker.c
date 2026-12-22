#include "wmbus_worker.h"
#include "wmbus_presets.h"
#include "wmbus_radio.h"
#include "wmbus_slicer.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_subghz.h>
#include <furi_hal_light.h>
#include <furi_hal_resources.h>
#include <lib/subghz/devices/devices.h>
#include <lib/subghz/devices/preset.h>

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
    if(f < 868000000 || f > 869500000) f = wmbus_freq_for(w->mode);

    if(is_external) {
        subghz_devices_reset(dev);
        subghz_devices_idle(dev);
        subghz_devices_load_preset(
            dev, FuriHalSubGhzPresetCustom, (uint8_t*)wmbus_preset_for(w->mode));
        subghz_devices_set_frequency(dev, f);
        subghz_devices_flush_rx(dev);
        subghz_devices_set_rx(dev);
    } else {
        if(dev && !is_external) { wmbus_radio_release(dev); dev = NULL; }
        furi_hal_subghz_reset();
        furi_hal_subghz_load_custom_preset((uint8_t*)wmbus_preset_for(w->mode));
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

