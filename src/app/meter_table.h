#pragma once
/* The meter table: up to WMBUS_MAX_METERS rows, each allocated when it is
 * first needed. No furi includes, so it builds in the host tests; the
 * caller reads the heap and says whether a row may be allocated.
 *
 * A row is freed only by meter_table_clear: eviction rewrites it in place,
 * so a row pointer or index stays valid until then. Not thread-safe: the
 * app guards its table with app->lock. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "favourites.h"
#include "meter.h"

/* Heap left for everything allocated after the rows: the radio thread's
 * stack (3 KB), decrypted texts, the SD log, file buffers for saving and
 * export, and the screens' own strings. */
#define METER_TABLE_HEAP_RESERVE  (8 * 1024)
/* The largest free block that must exist before a row is taken from the
 * heap: the total can look fine while the heap is in pieces too small for
 * a thread stack. */
#define METER_TABLE_BLOCK_RESERVE (4 * 1024)

typedef struct {
    WmbusMeter* rows[WMBUS_MAX_METERS]; /* [0, count) are allocated */
    size_t      count;
} MeterTable;

/* Whether the heap has room for one more row. */
bool meter_table_heap_allows(size_t free_heap, size_t max_free_block);

/* The row of (m, id), or NULL. */
WmbusMeter* meter_table_find(const MeterTable* t, uint16_t m, uint32_t id);

/* A zeroed row with manuf and id set, for a meter that has none. It is a
 * new one while the table is not full and `may_alloc`; else the least
 * recently heard row is reused, a pinned one only when all are pinned.
 * NULL when a row may not be allocated and there is none to reuse. */
WmbusMeter* meter_table_insert(
    MeterTable* t,
    const WmbusFavourites* pins,
    bool may_alloc,
    uint16_t m,
    uint32_t id);

/* Add a row read from meters.csv. A full table ignores it. Without
 * `may_alloc` it replaces the loaded row heard longest ago (by last_rtc,
 * pinned last) if it ranks above that one, and is left out otherwise.
 * Rows left out stay in the file: see meters_merge.h. */
void meter_table_load(
    MeterTable* t,
    const WmbusFavourites* pins,
    bool may_alloc,
    const WmbusMeter* loaded);

/* Free every row. */
void meter_table_clear(MeterTable* t);
