/* The meter table: see meter_table.h. */

#include "meter_table.h"

#include <stdlib.h>
#include <string.h>

bool meter_table_heap_allows(size_t free_heap, size_t max_free_block) {
    return free_heap >= METER_TABLE_HEAP_RESERVE + sizeof(WmbusMeter) &&
           max_free_block >= METER_TABLE_BLOCK_RESERVE;
}

WmbusMeter* meter_table_find(const MeterTable* t, uint16_t m, uint32_t id) {
    /* Linear scan: cap is small (32), no need for hash. */
    for(size_t i = 0; i < t->count; i++) {
        if(t->rows[i]->manuf == m && t->rows[i]->id == id) return t->rows[i];
    }
    return NULL;
}

/* The row to give up, NULL in an empty table: an unpinned one before a
 * pinned one, then the oldest, by the tick it was heard or, for rows just
 * loaded (no tick yet), by its RTC time. Ties keep the lowest index. */
static WmbusMeter* victim(const MeterTable* t, const WmbusFavourites* pins, bool by_rtc) {
    WmbusMeter* out = NULL;
    bool out_pinned = true;
    uint32_t out_age = 0;
    for(size_t i = 0; i < t->count; i++) {
        WmbusMeter* r = t->rows[i];
        bool pinned = wmbus_favourites_contains(pins, r->manuf, r->id);
        uint32_t age = by_rtc ? r->last_rtc : r->last_seen_tick;
        if(!out || (out_pinned && !pinned) || (pinned == out_pinned && age < out_age)) {
            out = r;
            out_pinned = pinned;
            out_age = age;
        }
    }
    return out;
}

static WmbusMeter* append(MeterTable* t) {
    /* The firmware's malloc crashes instead of returning NULL, hence
     * `may_alloc` in the callers. */
    WmbusMeter* row = malloc(sizeof(*row));
    t->rows[t->count++] = row;
    return row;
}

WmbusMeter* meter_table_insert(
    MeterTable* t,
    const WmbusFavourites* pins,
    bool may_alloc,
    uint16_t m,
    uint32_t id) {
    WmbusMeter* row = (may_alloc && t->count < WMBUS_MAX_METERS) ? append(t) :
                                                                   victim(t, pins, false);
    if(!row) return NULL;
    memset(row, 0, sizeof(*row));
    row->manuf = m;
    row->id = id;
    return row;
}

void meter_table_load(
    MeterTable* t,
    const WmbusFavourites* pins,
    bool may_alloc,
    const WmbusMeter* loaded) {
    if(t->count >= WMBUS_MAX_METERS) return;
    if(may_alloc) {
        *append(t) = *loaded;
        return;
    }
    WmbusMeter* old = victim(t, pins, true);
    if(!old) return;
    bool old_pinned = wmbus_favourites_contains(pins, old->manuf, old->id);
    bool new_pinned = wmbus_favourites_contains(pins, loaded->manuf, loaded->id);
    if(new_pinned != old_pinned ? new_pinned : loaded->last_rtc > old->last_rtc) *old = *loaded;
}

void meter_table_clear(MeterTable* t) {
    for(size_t i = 0; i < t->count; i++) {
        free(t->rows[i]);
        t->rows[i] = NULL;
    }
    t->count = 0;
}
