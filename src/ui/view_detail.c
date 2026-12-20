/* Detail scene: render the selected meter on the DetailCanvas widget. */

#include "../app/wmbus_app_i.h"
#include "../protocol/wmbus_link.h"
#include "../protocol/wmbus_manuf.h"
#include "../protocol/wmbus_medium.h"
#include "../drivers/engine/driver.h"
#include "detail_canvas.h"
#include <furi_hal_rtc.h>
#include <stdio.h>
#include <string.h>

static const char* skip_ws(const char* p) {
    while(*p == ' ' || *p == '\t') p++;
    return p;
}

static const char* take_word(const char* p, char* out, size_t cap) {
    p = skip_ws(p);
    size_t k = 0;
    while(*p && *p != ' ' && *p != '\t' && *p != '\n' && k < cap - 1) out[k++] = *p++;
    out[k] = 0;
    return p;
}

static const char* take_rest(const char* p, char* out, size_t cap) {
    p = skip_ws(p);
    size_t k = 0;
    while(*p && *p != '\n' && k < cap - 1) out[k++] = *p++;
    while(k > 0 && (out[k-1] == ' ' || out[k-1] == '\t')) k--;
    out[k] = 0;
    return p;
}

static bool keep_row(const char* label, const char* value) {
    if(!*value) return false;
    if((!strcmp(label, "Rad") || !strcmp(label, "Room")) && !strcmp(value, "0.00 C"))
        return false;
    return true;
}

/* Driver text is "Title\nLabel  Value\nLabel  Value\n..."
 * The first line is the title (the model on the Info page), so we
 * skip it and treat each subsequent line as one row. */
static size_t parse_rows(const char* text, DetailRow* rows, size_t cap) {
    if(!text || !*text) return 0;
    const char* nl = strchr(text, '\n');
    if(nl && *(nl + 1)) text = nl + 1;

    size_t n = 0;
    const char* p = text;
    while(*p && n < cap) {
        DetailRow row;
        p = take_word(p, row.label, sizeof(row.label));
        if(!*row.label) { if(*p == '\n') p++; continue; }
        p = take_rest(p, row.value, sizeof(row.value));
        if(*p == '\n') p++;
        if(keep_row(row.label, row.value)) rows[n++] = row;
    }
    return n;
}

/* Identity, pin state and RSSI sparkline for the Info page: the parts that
 * change with every packet, so the live refresh pushes only these. */
static void push_header(WmbusApp* app, const WmbusMeter* mt, bool pinned) {
    char m[4]; wmbus_manuf_decode(mt->manuf, m);
    const char* model = wmbus_engine_model_name(mt->manuf, mt->version, mt->medium);
    const char* med   = wmbus_medium_str(mt->medium);

    char id_line[24];
    snprintf(id_line, sizeof(id_line), "%s %08lX", m, (unsigned long)mt->id);

    /* The routing bytes, so a screenshot is enough to find or write the
     * driver for a meter, including one no driver claims. */
    char type_line[24];
    snprintf(type_line, sizeof(type_line), "V=%02X T=%02X CI=%02X",
             mt->version, mt->medium, mt->ci);

    const char* badge = "";
    bool locked = mt->encrypted && !mt->decrypted_ok;
    if(mt->encrypted) {
        if(mt->decrypted_ok)  badge = "DEC";
        else if(mt->have_key) badge = "BAD";
        else                  badge = "ENC";
    }
    detail_canvas_set_pinned(app->detail_canvas, pinned);
    detail_canvas_set_header(app->detail_canvas, id_line, model ? model : "",
                             med ? med : "", type_line,
                             mt->rssi, mt->telegram_count, badge, locked);

    /* A meter heard this session counts from its tick; one restored from
     * meters.csv only has the RTC time it was last heard. */
    uint32_t since = 0;
    if(!mt->restored) {
        since = (furi_get_tick() - mt->last_seen_tick) / furi_kernel_get_tick_frequency();
    } else if(mt->last_rtc) {
        uint32_t now = furi_hal_rtc_get_timestamp();
        if(now > mt->last_rtc) since = now - mt->last_rtc;
    }
    detail_canvas_set_timing(app->detail_canvas, mt->interval_s, since);

    int8_t hist[RSSI_HIST_LEN];
    size_t n = rssi_hist_copy(&mt->rssi_hist, hist, RSSI_HIST_LEN);
    detail_canvas_set_rssi_history(app->detail_canvas, hist, n);
}

/* Decoded rows and the latest APDU for the Data page; OK there flips into
 * raw bytes for forensics or RE work. On entry (`live` false) the canvas
 * starts on the Info page in fields mode; a live update keeps the page,
 * scroll position and raw toggle. */
static void push_data(WmbusApp* app, const WmbusMeter* mt, bool live) {
    DetailRow rows[16];
    size_t n = parse_rows(mt->text, rows, 15);
    /* The TPL status byte: first when it reports a problem, so an alarm
     * or low battery shows without scrolling, else last under the
     * readings. */
    if(mt->has_status) {
        DetailRow st;
        snprintf(st.label, sizeof(st.label), "Status");
        wmbus_tpl_status_str(mt->status, st.value, sizeof(st.value));
        if(mt->status) {
            memmove(&rows[1], &rows[0], n * sizeof(rows[0]));
            rows[0] = st;
        } else {
            rows[n] = st;
        }
        n++;
    }
    if(live) {
        detail_canvas_update_data(app->detail_canvas, rows, n, mt->apdu, mt->apdu_len);
    } else {
        detail_canvas_set_rows(app->detail_canvas, rows, n);
        detail_canvas_set_raw(app->detail_canvas, mt->apdu, mt->apdu_len);
    }
    app->detail_shown_count = mt->telegram_count;
}

/* [< Scan] on the Info page: leave exactly as the Back key does. */
static void on_leave(void* ctx) {
    WmbusApp* app = ctx;
    scene_manager_handle_back_event(app->scene_manager);
}

/* [OK Pin] / [OK Unpin] on the Info page: toggle the shown meter's pin
 * and save favourites.csv. A full set (32 pins) leaves it unpinned. */
static void on_pin(void* ctx) {
    WmbusApp* app = ctx;
    WmbusFavourites copy;
    bool pinned = false, changed = false;
    if(furi_mutex_acquire(app->lock, 50) != FuriStatusOk) return;
    changed = wmbus_favourites_toggle(&app->favourites, app->detail_manuf, app->detail_id);
    pinned = wmbus_favourites_contains(&app->favourites, app->detail_manuf, app->detail_id);
    copy = app->favourites;
    furi_mutex_release(app->lock);
    /* SD write outside the lock, so the worker never waits on it. */
    if(changed) wmbus_favourites_save(app->storage, &copy);
    detail_canvas_set_pinned(app->detail_canvas, pinned);
}

/* Finder opened / closed on the Signal page: the worker beeps for this
 * meter only while it is open, and the backlight stays on so the dBm can
 * be read while walking around. */
static void set_finder(WmbusApp* app, bool on) {
    if(app->finder_active == on) return;
    app->finder_active = on;
    if(app->notifications)
        notification_message(app->notifications, on ? &sequence_display_backlight_enforce_on
                                                    : &sequence_display_backlight_enforce_auto);
}

/* [OK Key] on a locked meter's Data page: type its key. Back from there
 * re-enters this scene, which starts again on the Info page. */
static void on_key(void* ctx) {
    WmbusApp* app = ctx;
    scene_manager_next_scene(app->scene_manager, WmbusSceneKeyEntry);
}

static void on_finder(void* ctx, bool on) {
    set_finder(ctx, on);
}

void wmbus_view_detail_enter(void* ctx) {
    WmbusApp* app = ctx;
    detail_canvas_set_leave_callback(app->detail_canvas, on_leave, app);
    detail_canvas_set_pin_callback(app->detail_canvas, on_pin, app);
    detail_canvas_set_finder_callback(app->detail_canvas, on_finder, app);
    detail_canvas_set_key_callback(app->detail_canvas, on_key, app);

    WmbusMeter mt;
    bool valid = false, pinned = false;
    if(furi_mutex_acquire(app->lock, 50) == FuriStatusOk) {
        if(app->selected >= 0 && (size_t)app->selected < app->meter_count) {
            mt = app->meters[app->selected];
            pinned = wmbus_favourites_contains(&app->favourites, mt.manuf, mt.id);
            valid = true;
        }
        furi_mutex_release(app->lock);
    }
    if(!valid) {
        detail_canvas_set_pinned(app->detail_canvas, false);
        detail_canvas_set_header(app->detail_canvas, "(no meter)", "", "", "", 0, 0, "", false);
        detail_canvas_set_rssi_history(app->detail_canvas, NULL, 0);
        detail_canvas_set_rows(app->detail_canvas, NULL, 0);
        detail_canvas_set_raw(app->detail_canvas, NULL, 0);
        view_dispatcher_switch_to_view(app->view_dispatcher, WmbusViewDetailCanvas);
        return;
    }

    push_header(app, &mt, pinned);
    push_data(app, &mt, false);

    /* Live refresh from the GUI tick: by (M, ID), not by `selected`,
     * because LRU eviction can hand this slot to another meter. */
    app->detail_manuf   = mt.manuf;
    app->detail_id      = mt.id;
    app->last_shown_seq = app->telegram_seq;
    app->on_detail_view = true;

    view_dispatcher_switch_to_view(app->view_dispatcher, WmbusViewDetailCanvas);
}

/* Called from every GUI tick while the detail screen is open. Updates the
 * identity, timing and sparkline, and the Data page rows and APDU when this meter
 * sent a new packet (the tick also fires for other meters); the page,
 * scroll position and raw toggle stay where the user left them.
 * If the meter was evicted the screen keeps its last frame. */
void wmbus_view_detail_refresh(WmbusApp* app) {
    if(!app->on_detail_view) return;

    WmbusMeter mt;
    bool found = false, pinned = false;
    if(furi_mutex_acquire(app->lock, 50) == FuriStatusOk) {
        pinned = wmbus_favourites_contains(&app->favourites, app->detail_manuf, app->detail_id);
        for(size_t i = 0; i < app->meter_count; i++) {
            if(app->meters[i].manuf == app->detail_manuf &&
               app->meters[i].id    == app->detail_id) {
                mt = app->meters[i];
                found = true;
                break;
            }
        }
        furi_mutex_release(app->lock);
    }
    if(!found) return;
    push_header(app, &mt, pinned);
    if(mt.telegram_count != app->detail_shown_count) push_data(app, &mt, true);
}

bool wmbus_view_detail_event(void* ctx, SceneManagerEvent ev) {
    (void)ctx; (void)ev; return false;
}

void wmbus_view_detail_exit(void* ctx) {
    WmbusApp* app = ctx;
    set_finder(app, false);
    app->on_detail_view = false;
}
