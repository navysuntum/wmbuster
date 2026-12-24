/* Host tests for the meter table: insert, find, eviction, loading, clearing,
 * the APDU and text of a row, and behaviour when the heap is short. The
 * module is included, so that its allocations can be counted. */

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_live;      /* blocks allocated and not freed; a row without
                         * APDU and text is one block */
static int s_allocs;    /* blocks allocated in total */
static size_t s_bytes;  /* what the live blocks take from the Flipper's heap */

/* As the firmware's heap: 8 bytes per block on top, sizes in steps of 8. */
#define HEAP_COST(n) ((((n) + 7) & ~(size_t)7) + 8)

static void* counting_malloc(size_t n) {
    s_live++;
    s_allocs++;
    s_bytes += HEAP_COST(n);
    max_align_t* p = malloc(sizeof(max_align_t) + n);
    *(size_t*)p = n;
    memset(p + 1, 0xA5, n); /* the table must not rely on zeroed memory */
    return p + 1;
}

static void counting_free(void* p) {
    if(!p) return;
    max_align_t* block = (max_align_t*)p - 1;
    size_t n = *(size_t*)block;
    s_live--;
    s_bytes -= HEAP_COST(n);
    memset(p, 0x5A, n); /* a pointer kept to it reads garbage */
    free(block);
}

#define malloc counting_malloc
#define free   counting_free
#include "../src/app/meter_table.c"
#include "../src/app/text_rows.h"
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
#define PLENTY ((size_t)1 << 20) /* spare memory for any row */

/* Insert meter `id` as heard at `tick`. */
static WmbusMeter* hear(
    MeterTable* t,
    const WmbusFavourites* pins,
    size_t spare,
    uint32_t id,
    uint32_t tick) {
    WmbusMeter* r = meter_table_insert(t, pins, spare, M, id);
    if(r) r->last_seen_tick = tick;
    return r;
}

static void fill(MeterTable* t, const WmbusFavourites* pins) {
    for(uint32_t id = 0; id < WMBUS_MAX_METERS; id++)
        hear(t, pins, PLENTY, id, 100 + id);
}

static void test_insert_and_find(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    CHECK(!meter_table_find(&t, M, 1));
    WmbusMeter* r = meter_table_insert(&t, &pins, PLENTY, M, 1);
    CHECK(r && r->manuf == M && r->id == 1);
    CHECK(r->telegram_count == 0 && meter_text(r)[0] == 0 && !r->restored);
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
    CHECK(hear(&t, &pins, PLENTY, 1000, 1000) == slot2);
    CHECK(!meter_table_find(&t, M, 2));
    CHECK(hear(&t, &pins, PLENTY, 1001, 1001) == t.rows[3]);
    CHECK(meter_table_find(&t, M, 0) && meter_table_find(&t, M, 1));
    CHECK(t.count == WMBUS_MAX_METERS && s_allocs == allocs);

    /* All pinned: the pinned one heard longest ago goes. */
    wmbus_favourites_clear(&pins);
    for(size_t i = 0; i < t.count; i++)
        wmbus_favourites_toggle(&pins, M, t.rows[i]->id);
    CHECK(hear(&t, &pins, PLENTY, 2000, 2000) == t.rows[0]);
    CHECK(!meter_table_find(&t, M, 0) && meter_table_find(&t, M, 1));

    meter_table_clear(&t);
    CHECK(s_live == 0);
}

static void test_low_heap(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    int allocs = s_allocs;
    CHECK(!meter_table_insert(&t, &pins, 0, M, 1)); /* nothing to reuse */
    CHECK(t.count == 0 && s_allocs == allocs);

    wmbus_favourites_toggle(&pins, M, 1);
    hear(&t, &pins, PLENTY, 1, 10);
    hear(&t, &pins, PLENTY, 2, 20);
    hear(&t, &pins, PLENTY, 3, 30);
    CHECK(hear(&t, &pins, 0, 4, 40) == t.rows[1]);
    CHECK(!meter_table_find(&t, M, 2) && meter_table_find(&t, M, 1));
    CHECK(t.count == 3 && s_live == 3);

    /* The heap recovers: rows are allocated again. */
    hear(&t, &pins, PLENTY, 5, 50);
    CHECK(t.count == 4 && s_live == 4);
    meter_table_clear(&t);

    /* The only row is reused, pinned or not. */
    hear(&t, &pins, PLENTY, 1, 10);
    CHECK(hear(&t, &pins, 0, 2, 20) == t.rows[0]);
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
    size_t spare,
    uint32_t id,
    uint32_t rtc) {
    WmbusMeter m = {0};
    m.manuf = M;
    m.id = id;
    m.last_rtc = rtc;
    m.restored = true;
    meter_table_load(t, pins, spare, &m);
}

static void test_load_more_than_fit(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    for(uint32_t id = 0; id < WMBUS_MAX_METERS + 8; id++)
        load(&t, &pins, PLENTY, id, id);
    CHECK(t.count == WMBUS_MAX_METERS && s_live == WMBUS_MAX_METERS);
    /* The first rows of the file stay, in file order. */
    for(size_t i = 0; i < t.count; i++)
        CHECK(t.rows[i]->id == i && t.rows[i]->restored);
    load(&t, &pins, 0, 99, 999);
    CHECK(!meter_table_find(&t, M, 99));
    meter_table_clear(&t);
    CHECK(s_live == 0);
}

static void test_load_low_heap(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    load(&t, &pins, 0, 1, 100);
    CHECK(t.count == 0 && s_live == 0);

    wmbus_favourites_toggle(&pins, M, 5);
    load(&t, &pins, PLENTY, 1, 300);
    load(&t, &pins, PLENTY, 2, 100);
    load(&t, &pins, 0, 3, 50); /* older than all loaded: dropped */
    CHECK(!meter_table_find(&t, M, 3));
    load(&t, &pins, 0, 4, 200); /* newer than meter 2 */
    CHECK(meter_table_find(&t, M, 4) && !meter_table_find(&t, M, 2));
    load(&t, &pins, 0, 5, 1); /* pinned: replaces the oldest */
    CHECK(meter_table_find(&t, M, 5) && !meter_table_find(&t, M, 4));
    load(&t, &pins, 0, 6, 1000); /* never takes a pinned row first */
    CHECK(meter_table_find(&t, M, 5) && meter_table_find(&t, M, 6));
    CHECK(!meter_table_find(&t, M, 1));
    CHECK(t.count == 2 && s_live == 2);
    meter_table_clear(&t);
    CHECK(s_live == 0);
}

static void test_heap_limits(void) {
    /* Room for one more row, and only with a block for what comes later. */
    const size_t need = METER_TABLE_HEAP_RESERVE + METER_ROW_MAX;
    CHECK(meter_table_spare(need, METER_TABLE_BLOCK_RESERVE, 0) >= METER_ROW_MAX);
    CHECK(meter_table_spare(need - 1, METER_TABLE_BLOCK_RESERVE, 0) < METER_ROW_MAX);
    CHECK(meter_table_spare(need, METER_TABLE_BLOCK_RESERVE - 1, 0) == 0);
    CHECK(meter_table_spare(METER_TABLE_HEAP_RESERVE - 1, METER_TABLE_BLOCK_RESERVE, 0) == 0);
    CHECK(meter_table_spare(0, 0, 0) == 0);
}

static void test_held(void) {
    CHECK(meter_table_held(50000, 48056) == 1944);
    CHECK(meter_table_held(50000, 50000) == 0);
    CHECK(meter_table_held(50000, 50008) == 0); /* another thread freed more */
    CHECK(meter_table_held(50000, 30000) == METER_TABLE_HELD_MAX); /* or took some */

    /* What is held counts towards the reserve, not towards the largest block. */
    const size_t need = METER_TABLE_HEAP_RESERVE + METER_ROW_MAX;
    const size_t block = METER_TABLE_BLOCK_RESERVE;
    CHECK(meter_table_spare(need - 1900, block, 1900) == METER_ROW_MAX);
    CHECK(meter_table_spare(need - 1901, block, 1900) == METER_ROW_MAX - 1);
    CHECK(meter_table_spare(METER_TABLE_HEAP_RESERVE - 1901, block, 1900) == 0);
    CHECK(meter_table_spare(need, block - 1, METER_TABLE_HELD_MAX) == 0);
    CHECK(meter_table_spare(0, 0, METER_TABLE_HELD_MAX) == 0);
}

/* A text of `len` characters: a title, then rows of 10. */
static const char* text_of(size_t len) {
    static char s[600];
    memset(s, 'x', sizeof(s));
    for(size_t i = 9; i < len; i += 10) s[i] = '\n';
    s[len] = 0;
    return s;
}

static const uint8_t k_apdu[100] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, [79] = 80, [80] = 81};

static bool holds(const WmbusMeter* r, size_t apdu_len, const char* text) {
    return r->apdu_len == apdu_len && strcmp(meter_text(r), text) == 0 &&
           (apdu_len == 0 || memcmp(meter_apdu(r), k_apdu, apdu_len) == 0);
}

static void test_data_takes_its_length(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    WmbusMeter* r = hear(&t, &pins, PLENTY, 1, 1);
    CHECK(s_live == 1 && holds(r, 0, ""));
    meter_table_set_data(r, PLENTY, NULL, 0, "");
    CHECK(s_live == 1);

    meter_table_set_data(r, PLENTY, k_apdu, 10, text_of(29));
    CHECK(s_live == 2 && holds(r, 10, text_of(29)));
    CHECK(s_bytes == HEAP_COST(sizeof(WmbusMeter)) + HEAP_COST(40));

    /* Shorter, then as long again: the block stays where it is. */
    int allocs = s_allocs;
    meter_table_set_data(r, PLENTY, k_apdu, 3, text_of(5));
    CHECK(holds(r, 3, text_of(5)));
    meter_table_set_data(r, PLENTY, k_apdu, 10, text_of(29));
    CHECK(s_allocs == allocs && holds(r, 10, text_of(29)));

    /* The longest: never more than METER_ROW_MAX for the row. */
    meter_table_set_data(r, PLENTY, k_apdu, 80, text_of(199));
    CHECK(holds(r, 80, text_of(199)) && s_bytes <= METER_ROW_MAX + 8);
    /* Past the limits: 80 bytes, and the rows that fit whole. */
    meter_table_set_data(r, PLENTY, k_apdu, 100, text_of(500));
    CHECK(holds(r, 80, text_of(190)));
    /* No APDU, whatever length comes with it. */
    meter_table_set_data(r, PLENTY, NULL, 7, "t");
    CHECK(holds(r, 0, "t"));
    CHECK(meter_table_find(&t, M, 1) == r);
    meter_table_clear(&t);
    CHECK(s_live == 0 && s_bytes == 0);
}

static void test_data_without_memory(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    /* No block at all: the row lives, without text. */
    WmbusMeter* r = hear(&t, &pins, PLENTY, 1, 1);
    meter_table_set_data(r, 0, k_apdu, 10, "text");
    CHECK(s_live == 1 && holds(r, 0, ""));

    meter_table_set_data(r, PLENTY, k_apdu, 10, text_of(29)); /* 40 bytes */
    int allocs = s_allocs;
    /* What fits is taken whole; the text before the APDU, by whole rows. */
    meter_table_set_data(r, 0, k_apdu, 10, text_of(20));
    CHECK(holds(r, 10, text_of(20)));
    meter_table_set_data(r, 0, k_apdu, 30, text_of(30));
    CHECK(holds(r, 9, text_of(30)));
    meter_table_set_data(r, 0, k_apdu, 80, text_of(199));
    CHECK(holds(r, 9, text_of(30)));
    /* 48 bytes and the block header are needed: one byte short of that. */
    meter_table_set_data(r, 55, k_apdu, 10, text_of(37));
    CHECK(s_allocs == allocs && r->apdu_len == 2);
    meter_table_set_data(r, 56, k_apdu, 10, text_of(37));
    CHECK(s_allocs == allocs + 1 && holds(r, 10, text_of(37)));
    meter_table_clear(&t);
    CHECK(s_live == 0);
}

/* A title whose rows did not fit must not pass for the reading. */
static void test_title_only_has_no_value(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    char value[WMBUS_VALUE_LEN];
    WmbusMeter* r = hear(&t, &pins, PLENTY, 1, 1);
    meter_table_set_data(r, PLENTY, NULL, 0, "Locked (mode 5)\n"); /* 24 bytes */
    CHECK(holds(r, 0, "Locked (mode 5)\n")); /* it has no other rows: kept */
    static const char* const cut[] = {
        "Diehl IZAR water\nVolume  193.457 m3\n", "A title of more than 24 letters\nVolume  1 m3\n"};
    for(size_t i = 0; i < 2; i++) {
        meter_table_set_data(r, 0, k_apdu, 10, cut[i]);
        wmbus_text_summary(meter_text(r), value, sizeof(value));
        CHECK(value[0] == 0 && holds(r, 10, ""));
    }
    meter_table_set_data(r, 0, k_apdu, 10, "Water\nNow  1 m3\nOld  2 m3\n");
    wmbus_text_summary(meter_text(r), value, sizeof(value));
    CHECK(!strcmp(value, "1 m3") && !strcmp(meter_text(r), "Water\nNow  1 m3\n"));
    meter_table_clear(&t);
}

/* Eviction: the row stays where it is and shows nothing of the old meter. */
static void test_data_eviction(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    fill(&t, &pins);
    for(size_t i = 0; i < t.count; i++)
        meter_table_set_data(t.rows[i], PLENTY, k_apdu, 80, text_of(199));
    CHECK(s_live == 2 * WMBUS_MAX_METERS);

    WmbusMeter* slot = t.rows[0];
    CHECK(hear(&t, &pins, PLENTY, 1000, 1000) == slot);
    CHECK(holds(slot, 0, "") && s_live == 2 * WMBUS_MAX_METERS - 1); /* given back */
    meter_table_set_data(slot, PLENTY, k_apdu, 4, "short");
    CHECK(holds(slot, 4, "short") && slot->data_cap < 20);

    /* Heap short: the block is the only one to be had, so it is kept. */
    slot = t.rows[1];
    int allocs = s_allocs, live = s_live;
    CHECK(hear(&t, &pins, 0, 1001, 1001) == slot);
    CHECK(holds(slot, 0, "") && s_live == live);
    meter_table_set_data(slot, 0, k_apdu, 80, text_of(199));
    CHECK(holds(slot, 80, text_of(199)) && s_allocs == allocs);
    meter_table_clear(&t);
    CHECK(s_live == 0 && s_bytes == 0);
}

/* The detail screen and the export use a copy after the lock is released,
 * while the worker rewrites, evicts or frees the row. */
static void test_copy_is_independent(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    WmbusMeter* r = hear(&t, &pins, PLENTY, 1, 1);
    r->telegram_count = 5;
    meter_table_set_data(r, PLENTY, k_apdu, 10, "Water\nNow  1 m3\n");
    WmbusMeterCopy a, b, empty;
    memset(&a, 0xEE, sizeof(a)); /* on the stack: anything */
    wmbus_meter_copy(&a, r);
    CHECK(meter_apdu(&a.m) == a.data && a.m.data != r->data);

    meter_table_set_data(r, PLENTY, k_apdu + 1, 80, text_of(199)); /* moves the block */
    CHECK(a.m.id == 1 && a.m.telegram_count == 5 && holds(&a.m, 10, "Water\nNow  1 m3\n"));
    wmbus_meter_copy(&b, &a.m); /* the longest and back */
    wmbus_meter_copy(&a, r);
    CHECK(a.m.apdu_len == 80 && strcmp(meter_text(&a.m), text_of(199)) == 0);
    hear(&t, &pins, 0, 2, 2);
    wmbus_meter_copy(&empty, r);
    meter_table_clear(&t);
    CHECK(a.m.id == 1 && a.m.apdu_len == 80 && strcmp(meter_text(&a.m), text_of(199)) == 0);
    CHECK(holds(&b.m, 10, "Water\nNow  1 m3\n"));
    CHECK(empty.m.id == 2 && holds(&empty.m, 0, ""));
}

/* A loaded row is never cut: what does not fit stays in the file. */
static void test_load_data(void) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    WmbusMeterCopy m;
    wmbus_meter_copy_init(&m);
    m.m.manuf = M;
    m.m.id = 1;
    m.m.last_rtc = 100;
    wmbus_meter_data_put(&m.m, k_apdu, 10, text_of(29)); /* 40 bytes */
    meter_table_load(&t, &pins, METER_ROW_MAX, &m.m);
    CHECK(t.count == 1 && holds(t.rows[0], 10, text_of(29)) && t.rows[0]->data != m.data);
    CHECK(s_bytes == HEAP_COST(sizeof(WmbusMeter)) + HEAP_COST(40));

    /* Heard later, but longer than the block, and no memory for another. */
    m.m.id = 2;
    m.m.last_rtc = 200;
    wmbus_meter_data_put(&m.m, k_apdu, 10, text_of(39));
    meter_table_load(&t, &pins, 0, &m.m);
    CHECK(t.count == 1 && t.rows[0]->id == 1 && holds(t.rows[0], 10, text_of(29)));
    /* With memory for its data only, or short enough, it takes the row. */
    meter_table_load(&t, &pins, METER_ROW_MAX - 1, &m.m);
    CHECK(t.count == 1 && t.rows[0]->id == 2 && holds(t.rows[0], 10, text_of(39)));
    m.m.id = 3;
    m.m.last_rtc = 300;
    wmbus_meter_data_put(&m.m, k_apdu, 1, "t");
    meter_table_load(&t, &pins, 0, &m.m);
    CHECK(t.count == 1 && t.rows[0]->id == 3 && holds(t.rows[0], 1, "t"));
    meter_table_clear(&t);
    CHECK(s_live == 0);
}

/* Any mix of telegrams on a small heap: the reserve is never touched, and a
 * meter that got a row by allocation gets its first text whole. */
static void test_heap_budget(void) {
    WmbusFavourites pins = {0};
    uint32_t rnd = 12345;
    for(size_t budget = 0; budget < 16000; budget += 333) {
        MeterTable t = {0};
        for(uint32_t step = 0; step < 2000; step++) {
            rnd = rnd * 1103515245u + 12345u;
            uint32_t id = (rnd >> 16) % 48, len = (rnd >> 8) % 200, n = (rnd >> 20) % 81;
            size_t before = t.count;
            WmbusMeter* r = meter_table_find(&t, M, id);
            if(!r) r = hear(&t, &pins, budget - s_bytes, id, step);
            CHECK(s_bytes <= budget);
            if(!r) continue;
            r->last_seen_tick = step;
            meter_table_set_data(r, budget - s_bytes, k_apdu, n, text_of(len));
            CHECK(s_bytes <= budget);
            CHECK(r->id == id && meter_table_find(&t, M, id) == r);
            if(t.count > before) CHECK(holds(r, n, text_of(len)));
        }
        meter_table_clear(&t);
        CHECK(s_live == 0 && s_bytes == 0);
    }
}

/* Load 32 rows from a heap with `heap` bytes free, `held` of them taken by
 * the buffers meanwhile and `counted` of those known to the table. Returns
 * the rows; *low is the least that was free, *left what is free after. */
static size_t load_all(size_t heap, size_t held, size_t counted, size_t* low, size_t* left) {
    MeterTable t = {0};
    WmbusFavourites pins = {0};
    WmbusMeterCopy m;
    *low = heap - held;
    for(uint32_t id = 0; id < WMBUS_MAX_METERS; id++) {
        wmbus_meter_copy_init(&m);
        m.m.manuf = M;
        m.m.id = id;
        m.m.last_rtc = 1000 + (id * 7) % 32; /* some rank above loaded ones */
        wmbus_meter_data_put(&m.m, k_apdu, 20 + id, text_of(60 + (id * 37) % 140));
        size_t now = heap - held - s_bytes;
        meter_table_load(&t, &pins, meter_table_spare(now, now, counted), &m.m);
        CHECK(s_bytes <= heap - held);
        if(heap - held - s_bytes < *low) *low = heap - held - s_bytes;
    }
    size_t rows = t.count;
    *left = heap - s_bytes;
    meter_table_clear(&t);
    CHECK(s_live == 0 && s_bytes == 0);
    return rows;
}

/* The buffers cost no rows, and neither the reserve after the load nor what
 * is really free during it is given up for that. */
static void test_load_beside_buffers(void) {
    const size_t held = 1944;
    size_t low, left, gained = 0;
    for(size_t heap = 4096; heap < 24000; heap += 40) {
        size_t alone = load_all(heap, 0, 0, &low, &left);
        size_t uncounted = load_all(heap, held, 0, &low, &left);
        size_t rows = load_all(heap, held, held, &low, &left);
        CHECK(rows == alone && rows >= uncounted);
        if(rows) CHECK(left >= METER_TABLE_HEAP_RESERVE);
        if(rows) CHECK(low >= METER_TABLE_HEAP_RESERVE - METER_TABLE_HELD_MAX);
        if(rows - uncounted > gained) gained = rows - uncounted;
    }
    CHECK(gained >= 5);
}

int main(void) {
    test_insert_and_find();
    test_full_table_eviction();
    test_low_heap();
    test_clear_and_refill();
    test_load_more_than_fit();
    test_load_low_heap();
    test_heap_limits();
    test_held();
    test_data_takes_its_length();
    test_data_without_memory();
    test_title_only_has_no_value();
    test_data_eviction();
    test_copy_is_independent();
    test_load_data();
    test_heap_budget();
    test_load_beside_buffers();
    if(failures) {
        printf("meter_table: %d failures\n", failures);
        return 1;
    }
    printf("meter_table: all tests passed\n");
    return 0;
}
