/* Meter list scene: snapshot app->meters[] under the lock, sort and
 * filter (meter_order.c), push the result to ScanCanvas. The widget owns its own
 * cursor/scroll state; we re-render row contents in place. */

#include "../app/wmbus_app_i.h"
#include "../app/meter_order.h"
#include "../protocol/wmbus_manuf.h"
#include "../protocol/wmbus_medium.h"
#include "../drivers/engine/driver.h"
#include "../radio/wmbus_worker.h"
#include "scan_canvas.h"
#include <furi_hal_light.h>
#include <furi_hal_resources.h>
#include <stdio.h>
#include <string.h>

/* Compact per-row snapshot used outside the lock. */

typedef struct {
    uint16_t manuf;
    uint32_t id;
    uint8_t  version;
    uint8_t  medium;
    int8_t   rssi;
    bool     encrypted;
    bool     have_key;
    bool     decrypted_ok;
    bool     pinned;
    bool     restored;
    uint32_t last_seen_tick;
    uint32_t telegram_count;
    char     last_value[32];
} MeterRow;

static bool snapshot(WmbusApp* app, MeterRow* snap, size_t* total_out,
                     WmbusFilter* fout, WmbusSort* sout) {
    /* Short timeout — never block the GUI thread on the worker. */
    if(furi_mutex_acquire(app->lock, 25) != FuriStatusOk) return false;
    size_t n = app->meter_count;
    *total_out = n;
    *fout = app->settings.filter;
    *sout = app->settings.sort;
    for(size_t i = 0; i < n; i++) {
        const WmbusMeter* m = &app->meters[i];
        snap[i].manuf   = m->manuf;
        snap[i].id      = m->id;
        snap[i].version = m->version;
        snap[i].medium  = m->medium;
        snap[i].rssi    = m->rssi;
        snap[i].encrypted = m->encrypted;
        snap[i].have_key = m->have_key;
        snap[i].decrypted_ok = m->decrypted_ok;
        snap[i].pinned = wmbus_favourites_contains(&app->favourites, m->manuf, m->id);
        snap[i].restored = m->restored;
        snap[i].last_seen_tick = m->last_seen_tick;
        snap[i].telegram_count = m->telegram_count;
        memcpy(snap[i].last_value, m->last_value, sizeof(snap[i].last_value));
    }
    furi_mutex_release(app->lock);
    return true;
}

/* ---- Friendly head string ----
 *
 * Compact, scannable format chosen so the user can tell two neighbouring
 * meters apart at a glance without the row ever overflowing the 128 px
 * canvas:
 *
 *   "FLO Gas 7132"   <- manufacturer (3 chars) + medium tag + last 4 of ID
 *   "TCH HCA 6014"
 *   "KAM Heat 5678"
 *
 * The last four hex digits are normally enough to disambiguate meters in
 * the same building (full IDs collide only across whole districts). Having
 * the medium as a word instead of a single letter also makes the list far
 * easier to read for non-technical users.
 */
static const char* medium_short(uint8_t med) {
    switch(med) {
        case 0x02: case 0x80:                       return "El";
        case 0x03:                                  return "Gas";
        /* 0x43 / 0xC3: Techem heat (see wmbus_medium.c). */
        case 0x04: case 0x0C: case 0x0D:
        case 0x43: case 0xC3:                       return "Heat";
        case 0x05:                                  return "Stm";
        /* 0x62 / 0x72: Techem's warm / cold water (see wmbus_medium.c). */
        case 0x06: case 0x15: case 0x62:            return "HotW";
        case 0x07: case 0x16: case 0x17: case 0x72: return "Wat";
        case 0x08:                                  return "HCA";
        case 0x0A: case 0x0B:                       return "Cool";
        case 0x1A:                                  return "Smk";
        case 0x1B:                                  return "Room";
        case 0x1C:                                  return "Gdet";
        case 0x28:                                  return "Sewg";
        default:                                    return "?";
    }
}

static void format_head(const MeterRow* r, char* head, size_t cap) {
    char m[4]; wmbus_manuf_decode(r->manuf, m);
    /* Last four hex digits of the ID — short and unique enough on a single
     * RF site, while leaving plenty of room for the value column. */
    unsigned tail = (unsigned)(r->id & 0xFFFFu);
    snprintf(head, cap, "%s %s %04X", m, medium_short(r->medium), tail);
}

/* ---- Header / footer label helpers ---- */

static void format_band(WmbusApp* app, char* out, size_t cap) {
    const char* mn = "T1";
    switch(app->settings.mode) {
        case WmbusModeT1:  mn = "T1";  break;
        case WmbusModeC1:  mn = "C1";  break;
        case WmbusModeCT:  mn = "T+C"; break;
        case WmbusModeS1:  mn = "S1";  break;
        default: break;
    }
    const char* radio = wmbus_worker_is_external(app->worker) ? "EXT" : "INT";
    unsigned f = (unsigned)(app->settings.freq_hz / 1000);
    snprintf(out, cap, "%u.%02u %s %s", f / 1000, (f / 10) % 100, mn, radio);
}

static const char* filter_label(WmbusFilter f) {
    switch(f) {
        case WmbusFilterTop10: return "Top10";
        case WmbusFilterTop5:  return "Top5";
        case WmbusFilterTop3:  return "Top3";
        case WmbusFilterMine:  return "Mine";
        default: return "All";
    }
}
static const char* sort_label(WmbusSort s) {
    switch(s) {
        case WmbusSortRecent:  return "Recent";
        case WmbusSortId:      return "ID";
        case WmbusSortPackets: return "Packets";
        default: return "Signal";
    }
}

/* ---- Tap callback bridge ---- */

static void on_pick(void* ctx, uint16_t meter_idx) {
    WmbusApp* app = ctx;
    app->selected = (int)meter_idx;
    scene_manager_next_scene(app->scene_manager, WmbusSceneDetail);
}

/* ---- Repopulate the canvas ---- */

static void rebuild(WmbusApp* app) {
    MeterRow snap[WMBUS_MAX_METERS];
    uint16_t order[WMBUS_MAX_METERS];
    WmbusFilter filter;
    WmbusSort   sort;
    size_t total = 0;
    if(!snapshot(app, snap, &total, &filter, &sort)) return;
    MeterOrderRow keys[WMBUS_MAX_METERS];
    for(size_t i = 0; i < total; i++) {
        keys[i].rssi           = snap[i].rssi;
        keys[i].pinned         = snap[i].pinned;
        keys[i].id             = snap[i].id;
        keys[i].last_seen_tick = snap[i].last_seen_tick;
        keys[i].telegram_count = snap[i].telegram_count;
    }
    size_t n = meter_order_build(keys, total, filter, sort, order);

    /* Translate ordered MeterRow → ScanRow for the widget. */
    static ScanRow rows[WMBUS_MAX_METERS];   /* GUI thread only */
    for(size_t i = 0; i < n; i++) {
        const MeterRow* r = &snap[order[i]];
        rows[i].meter_idx = order[i];
        rows[i].rssi = r->rssi;
        rows[i].encrypted = r->encrypted;
        rows[i].pinned = r->pinned;
        rows[i].restored = r->restored;
        format_head(r, rows[i].head, sizeof(rows[i].head));
        if(r->encrypted && !r->decrypted_ok) {
            /* Distinguish ENC (no key) vs BAD (key wrong/decrypt failed)
             * so the user can tell at a glance which meters need key
             * fixes vs which ones are not yet keyed at all. */
            const char* tag = r->have_key ? "BAD" : "ENC";
            strncpy(rows[i].value, tag, sizeof(rows[i].value) - 1);
            rows[i].value[sizeof(rows[i].value) - 1] = 0;
        } else {
            strncpy(rows[i].value, r->last_value, sizeof(rows[i].value) - 1);
            rows[i].value[sizeof(rows[i].value) - 1] = 0;
        }
    }
    scan_canvas_set_rows(app->scan_canvas, rows, n);
    /* Mine with nothing pinned heard yet: say why the list is empty. */
    scan_canvas_set_empty_text(app->scan_canvas,
                               (filter == WmbusFilterMine && total > 0) ? "No pinned meters" : "");

    char band[16];
    format_band(app, band, sizeof(band));
    scan_canvas_set_meta(app->scan_canvas, band,
                         filter_label(filter), sort_label(sort),
                         app->total_telegrams, "");
}

/* ---- Scene plumbing ---- */

void wmbus_view_meters_enter(void* ctx) {
    WmbusApp* app = ctx;
    scan_canvas_set_tap_callback(app->scan_canvas, on_pick, app);
    rebuild(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, WmbusViewScan);
    wmbus_scanning_start(app);
    app->on_meters_view = true;
    app->last_shown_seq = app->telegram_seq;
}

void wmbus_view_meters_refresh(WmbusApp* app) {
    if(!app->on_meters_view) return;
    rebuild(app);
}

bool wmbus_view_meters_event(void* ctx, SceneManagerEvent ev) {
    (void)ctx; (void)ev;
    return false;
}

void wmbus_view_meters_exit(void* ctx) {
    WmbusApp* app = ctx;
    app->on_meters_view = false;
    /* Worker keeps running across navigation; only the LED/notification
     * cue is gated by the led_active flag in wmbus_app.c. */
}
