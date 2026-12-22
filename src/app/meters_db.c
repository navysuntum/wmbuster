#include "meters_db.h"
#include <string.h>

WmbusMeter* meters_db_upsert(WmbusApp* app, uint16_t m, uint32_t id) {
    /* Linear scan: cap is small (32), no need for hash. */
    for(size_t i = 0; i < app->meter_count; i++) {
        if(app->meters[i].manuf == m && app->meters[i].id == id) {
            app->meters[i].last_seen_tick = furi_get_tick();
            app->meters[i].telegram_count++;
            app->meters[i].restored = false;
            return &app->meters[i];
        }
    }
    if(app->meter_count < WMBUS_MAX_METERS) {
        WmbusMeter* row = &app->meters[app->meter_count++];
        memset(row, 0, sizeof(*row));
        row->manuf = m;
        row->id = id;
        row->last_seen_tick = furi_get_tick();
        row->telegram_count = 1;
        return row;
    }
    /* Evict the least recently heard meter that is not pinned; only when
     * every row is pinned does a pinned one go. */
    size_t lru = 0;
    bool lru_pinned = true;
    for(size_t i = 0; i < app->meter_count; i++) {
        const WmbusMeter* r = &app->meters[i];
        bool pinned = wmbus_favourites_contains(&app->favourites, r->manuf, r->id);
        if(i == 0 || (lru_pinned && !pinned) ||
           (pinned == lru_pinned && r->last_seen_tick < app->meters[lru].last_seen_tick)) {
            lru = i;
            lru_pinned = pinned;
        }
    }
    memset(&app->meters[lru], 0, sizeof(app->meters[lru]));
    app->meters[lru].manuf = m;
    app->meters[lru].id = id;
    app->meters[lru].last_seen_tick = furi_get_tick();
    app->meters[lru].telegram_count = 1;
    return &app->meters[lru];
}


static int enc_text_find(const WmbusApp* app, uint16_t m, uint32_t id) {
    for(int i = 0; i < WMBUS_ENC_TEXTS; i++) {
        const WmbusEncText* e = app->enc_texts[i];
        if(e && e->manuf == m && e->id == id) return i;
    }
    return -1;
}

void meters_db_enc_text_put(WmbusApp* app, uint16_t m, uint32_t id, const char* text) {
    int slot = enc_text_find(app, m, id);
    for(int i = 0; slot < 0 && i < WMBUS_ENC_TEXTS; i++)
        if(!app->enc_texts[i]) slot = i;
    if(slot < 0) {
        slot = 0;
        for(int i = 1; i < WMBUS_ENC_TEXTS; i++)
            if(app->enc_texts[i]->tick < app->enc_texts[slot]->tick) slot = i;
    }
    WmbusEncText* e = app->enc_texts[slot];
    if(!e) e = app->enc_texts[slot] = malloc(sizeof(*e));
    e->manuf = m;
    e->id = id;
    e->tick = furi_get_tick();
    strncpy(e->text, text, sizeof(e->text) - 1);
    e->text[sizeof(e->text) - 1] = 0;
}

const char* meters_db_enc_text_get(const WmbusApp* app, uint16_t m, uint32_t id) {
    int i = enc_text_find(app, m, id);
    return i < 0 ? NULL : app->enc_texts[i]->text;
}

void meters_db_enc_text_free(WmbusApp* app) {
    for(int i = 0; i < WMBUS_ENC_TEXTS; i++) {
        free(app->enc_texts[i]);
        app->enc_texts[i] = NULL;
    }
}
