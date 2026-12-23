#include "meters_db.h"
#include "text_rows.h"
#include "../radio/wmbus_radio.h"
#include <string.h>

bool meters_db_may_alloc(const WmbusApp* app) {
    size_t free_heap = memmgr_get_free_heap();
    size_t radio = wmbus_radio_pending_heap(app->settings.module);
    return free_heap > radio &&
           meter_table_heap_allows(free_heap - radio, memmgr_heap_get_max_free_block());
}

WmbusMeter* meters_db_upsert(WmbusApp* app, uint16_t m, uint32_t id) {
    WmbusMeter* row = meter_table_find(&app->meters, m, id);
    if(row) {
        row->telegram_count++;
        row->restored = false;
    } else {
        row = meter_table_insert(&app->meters, &app->favourites, meters_db_may_alloc(app), m, id);
        if(!row) return NULL;
        row->telegram_count = 1;
    }
    row->last_seen_tick = furi_get_tick();
    return row;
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
    wmbus_text_copy(e->text, sizeof(e->text), text);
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
