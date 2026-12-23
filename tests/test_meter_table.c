/* Host tests for the meter table: insert, find, eviction, loading, clearing
 * and behaviour when the heap is short. The module is included, so that its
 * allocations can be counted. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_live;   /* rows allocated and not freed */
static int s_allocs; /* rows allocated in total */

static void* counting_malloc(size_t n) {
    s_live++;
    s_allocs++;
    void* p = malloc(n);
    memset(p, 0xA5, n); /* the table must not rely on zeroed memory */
    return p;
}

static void counting_free(void* p) {
    if(p) s_live--;
    free(p);
}

#define malloc counting_malloc
#define free   counting_free
#include "../src/app/meter_table.c"
#undef malloc
#undef free

static int failures = 0;

#define CHECK(cond)                                             \
    do {                                                        \
        if(!(cond)) {                                           \
            printf("FAIL %s:%d: %s\n", __func__, __LINE__, #cond); \
            failures++;                                         \
        }                                                       \
    } while(0)

#define M 0x1234

/* Insert meter `id` as heard at `tick`. */
static WmbusMeter* hear(
    MeterTable* t,
    const WmbusFavourites* pins,
    bool may_alloc,
    uint32_t id,
    uint32_t tick) {
    WmbusMeter* r = meter_table_insert(t, pins, may_alloc, M, id);
    if(r) r->last_seen_tick = tick;
    return r;
}

static void fill(MeterTable* t, const WmbusFavourites* pins) {
    for(uint32_t id = 0; id < WMBUS_MAX_METERS; id++)
        hear(t, pins, true, id, 100 + id);
}

static void test_insert_and_find(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    CHECK(!meter_table_find(&t, M, 1));
    WmbusMeter* r = meter_table_insert(&t, &pins, true, M, 1);
    CHECK(r && r->manuf == M && r->id == 1);
    CHECK(r->telegram_count == 0 && r->text[0] == 0 && !r->restored);
    CHECK(meter_table_find(&t, M, 1) == r);
    CHECK(!meter_table_find(&t, M + 1, 1));
    CHECK(!meter_table_find(&t, M, 2));
    CHECK(t.count == 1 && s_live == 1);
    meter_table_clear(&t);
    CHECK(t.count == 0 && s_live == 0);
}

static void test_full_table_eviction(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    wmbus_favourites_toggle(&pins, M, 0); /* the two oldest are pinned */
    wmbus_favourites_toggle(&pins, M, 1);
    fill(&t, &pins);
    CHECK(t.count == WMBUS_MAX_METERS && s_live == WMBUS_MAX_METERS);

    WmbusMeter* slot2 = t.rows[2];
    int allocs = s_allocs;
    CHECK(hear(&t, &pins, true, 1000, 1000) == slot2);
    CHECK(!meter_table_find(&t, M, 2));
    CHECK(hear(&t, &pins, true, 1001, 1001) == t.rows[3]);
    CHECK(meter_table_find(&t, M, 0) && meter_table_find(&t, M, 1));
    CHECK(t.count == WMBUS_MAX_METERS && s_allocs == allocs);

    /* All pinned: the pinned one heard longest ago goes. */
    wmbus_favourites_clear(&pins);
    for(size_t i = 0; i < t.count; i++)
        wmbus_favourites_toggle(&pins, M, t.rows[i]->id);
    CHECK(hear(&t, &pins, true, 2000, 2000) == t.rows[0]);
    CHECK(!meter_table_find(&t, M, 0) && meter_table_find(&t, M, 1));

    meter_table_clear(&t);
    CHECK(s_live == 0);
}

static void test_low_heap(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    int allocs = s_allocs;
    CHECK(!meter_table_insert(&t, &pins, false, M, 1)); /* nothing to reuse */
    CHECK(t.count == 0 && s_allocs == allocs);

    wmbus_favourites_toggle(&pins, M, 1);
    hear(&t, &pins, true, 1, 10);
    hear(&t, &pins, true, 2, 20);
    hear(&t, &pins, true, 3, 30);
    CHECK(hear(&t, &pins, false, 4, 40) == t.rows[1]);
    CHECK(!meter_table_find(&t, M, 2) && meter_table_find(&t, M, 1));
    CHECK(t.count == 3 && s_live == 3);

    /* The heap recovers: rows are allocated again. */
    hear(&t, &pins, true, 5, 50);
    CHECK(t.count == 4 && s_live == 4);
    meter_table_clear(&t);

    /* The only row is reused, pinned or not. */
    hear(&t, &pins, true, 1, 10);
    CHECK(hear(&t, &pins, false, 2, 20) == t.rows[0]);
    CHECK(t.count == 1 && s_live == 1 && !meter_table_find(&t, M, 1));
    meter_table_clear(&t);
    CHECK(s_live == 0);
}

static void test_clear_and_refill(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    meter_table_clear(&t); /* empty */
    for(int round = 0; round < 3; round++) {
        fill(&t, &pins);
        CHECK(t.count == WMBUS_MAX_METERS && s_live == WMBUS_MAX_METERS);
        meter_table_clear(&t);
        CHECK(t.count == 0 && s_live == 0);
        CHECK(!meter_table_find(&t, M, 0) && !t.rows[0]);
    }
}

static void load(
    MeterTable* t,
    const WmbusFavourites* pins,
    bool may_alloc,
    uint32_t id,
    uint32_t rtc) {
    WmbusMeter m = {0};
    m.manuf = M;
    m.id = id;
    m.last_rtc = rtc;
    m.restored = true;
    meter_table_load(t, pins, may_alloc, &m);
}

static void test_load_more_than_fit(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    for(uint32_t id = 0; id < WMBUS_MAX_METERS + 8; id++)
        load(&t, &pins, true, id, id);
    CHECK(t.count == WMBUS_MAX_METERS && s_live == WMBUS_MAX_METERS);
    /* The first rows of the file stay, in file order. */
    for(size_t i = 0; i < t.count; i++)
        CHECK(t.rows[i]->id == i && t.rows[i]->restored);
    load(&t, &pins, false, 99, 999);
    CHECK(!meter_table_find(&t, M, 99));
    meter_table_clear(&t);
    CHECK(s_live == 0);
}

static void test_load_low_heap(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    load(&t, &pins, false, 1, 100);
    CHECK(t.count == 0 && s_live == 0);

    wmbus_favourites_toggle(&pins, M, 5);
    load(&t, &pins, true, 1, 300);
    load(&t, &pins, true, 2, 100);
    load(&t, &pins, false, 3, 50); /* older than all loaded: dropped */
    CHECK(!meter_table_find(&t, M, 3));
    load(&t, &pins, false, 4, 200); /* newer than meter 2 */
    CHECK(meter_table_find(&t, M, 4) && !meter_table_find(&t, M, 2));
    load(&t, &pins, false, 5, 1); /* pinned: replaces the oldest */
    CHECK(meter_table_find(&t, M, 5) && !meter_table_find(&t, M, 4));
    load(&t, &pins, false, 6, 1000); /* never takes a pinned row first */
    CHECK(meter_table_find(&t, M, 5) && meter_table_find(&t, M, 6));
    CHECK(!meter_table_find(&t, M, 1));
    CHECK(t.count == 2 && s_live == 2);
    meter_table_clear(&t);
    CHECK(s_live == 0);
}

static void test_heap_limits(void) {
    const size_t need = METER_TABLE_HEAP_RESERVE + sizeof(WmbusMeter);
    CHECK(meter_table_heap_allows(need, METER_TABLE_BLOCK_RESERVE));
    CHECK(!meter_table_heap_allows(need - 1, METER_TABLE_BLOCK_RESERVE));
    CHECK(!meter_table_heap_allows(need, METER_TABLE_BLOCK_RESERVE - 1));
    CHECK(!meter_table_heap_allows(0, 0));
}

int main(void) {
    test_insert_and_find();
    test_full_table_eviction();
    test_low_heap();
    test_clear_and_refill();
    test_load_more_than_fit();
    test_load_low_heap();
    test_heap_limits();
    if(failures) {
        printf("meter_table: %d failures\n", failures);
        return 1;
    }
    printf("meter_table: all tests passed\n");
    return 0;
}
