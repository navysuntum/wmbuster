/* Host-side tests for meters that send in clear and encrypted under one ID
 * (src/app/meter_kinds.c). Timings and readings are synthetic. */

#include "../src/app/meter_data.h"
#include "../src/app/meter_kinds.h"
#include "../src/drivers/engine/driver.h"
#include "../src/protocol/wmbus_compact.h"

#include <stdio.h>
#include <string.h>

/* No drivers: the engine falls back to the walker and its hex dumps. */
const WmbusDriver* const wmbus_engine_registry[] = {NULL};
const size_t wmbus_engine_registry_len = 0;

static int failures = 0;

static void check(const char* name, int ok) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if(!ok) failures++;
}

/* The texts without values come from the code that writes them, so a change
 * of wording there fails here. */
static void test_has_reading(void) {
    char text[WMBUS_TEXT_MAX] = "";
    check("no reading: new row", !wmbus_text_has_reading(text));

    static const uint8_t vol[] = {0x04, 0x13, 0x39, 0x30, 0x00, 0x00};
    WmbusDecodeCtx ctx = {.manuf = 0x0443, .medium = 0x07, .ci = 0x78,
                          .apdu = vol, .apdu_len = sizeof(vol)};
    wmbus_engine_decode_ctx(&ctx, text, sizeof(text));
    check("reading: OMS records", wmbus_text_has_reading(text));
    ctx.ci = 0xA2;
    wmbus_engine_decode_ctx(&ctx, text, sizeof(text));
    check("no reading: proprietary dump", !wmbus_text_has_reading(text));
    ctx.ci = 0x78;
    ctx.apdu_len = 0;
    wmbus_engine_decode_ctx(&ctx, text, sizeof(text));
    check("no reading: no decoder", !wmbus_text_has_reading(text));
    for(int r = WmbusCompactUnknownFormat; r <= WmbusCompactMalformed; r++) {
        wmbus_compact_render_fail((WmbusCompactResult)r, 0x0443, 0x07, 0x1234,
                                  text, sizeof(text));
        check("no reading: failed compact frame", !wmbus_text_has_reading(text));
    }
}

#define CLEAR     "Water\nNow  1.0 m3\n"
#define DECRYPTED "Decrypted OK\nVolume  1.0 m^3\n"
#define LOCKED    "Locked (mode 5)\nNo key on file\n"
#define BARE      "ABC Unknown\nStatus  proprietary\n"

static bool takes(bool enc, bool dec, const char* shown, MeterKind kind, bool next_dec,
                  const char* text) {
    WmbusMeterCopy m;
    wmbus_meter_copy_init(&m);
    m.m.encrypted = enc;
    m.m.decrypted_ok = dec;
    wmbus_meter_data_put(&m.m, NULL, 0, shown);
    return meter_takes_row(&m.m, kind, next_dec, text);
}

static void test_takes_row(void) {
    const MeterKind C = MeterKindClear, E = MeterKindEncrypted;
    check("new row takes a locked telegram", takes(false, false, "", E, false, LOCKED));
    check("new row takes a clear one", takes(false, false, "", C, false, CLEAR));
    check("clear replaces locked", takes(true, false, LOCKED, C, false, CLEAR));
    check("locked keeps clear", !takes(false, false, CLEAR, E, false, LOCKED));
    check("decrypted keeps clear", !takes(false, false, CLEAR, E, true, DECRYPTED));
    check("clear replaces decrypted", takes(true, true, DECRYPTED, C, false, CLEAR));
    check("decrypted replaces locked", takes(true, false, LOCKED, E, true, DECRYPTED));
    check("decrypted replaces a dump", takes(false, false, BARE, E, true, DECRYPTED));
    check("dump keeps decrypted", !takes(true, true, DECRYPTED, C, false, BARE));
    check("locked keeps decrypted", !takes(true, true, DECRYPTED, E, false, LOCKED));
    check("locked updates locked", takes(true, false, LOCKED, E, false, LOCKED));
    check("newest clear wins", takes(false, false, CLEAR, C, false, CLEAR));
    check("newest decrypted wins", takes(true, true, DECRYPTED, E, true, DECRYPTED));
}

static void test_lock(void) {
    WmbusMeter m;
    memset(&m, 0, sizeof(m));
    check("no lock", meter_lock(&m) == MeterLockNone && !meter_has_both(&m));
    m.enc.heard = true;
    check("closed", meter_lock(&m) == MeterLockClosed && meter_has_both(&m));
    m.enc.have_key = true;
    check("key does not fit", meter_lock(&m) == MeterLockBad);
    m.enc.decrypted_ok = true;
    check("open", meter_lock(&m) == MeterLockOpen);
    m.encrypted = true;
    check("encrypted only: no second page", !meter_has_both(&m));
}

static void hear(WmbusMeter* m, MeterKind k, uint32_t ms) {
    m->last_seen_tick = ms;
    meter_gaps_push(&m->gaps[k], ms);
    uint32_t s = meter_interval_estimate(&m->gaps[k]);
    if(s) m->interval_s[k] = s;
}

static bool next_is(const WmbusMeter* m, uint32_t ms, uint32_t interval, uint32_t since) {
    uint32_t i, s;
    meter_next_packet(m, ms, &i, &s);
    if(i == interval && s == since) return true;
    printf("     got %u / %u\n", (unsigned)i, (unsigned)s);
    return false;
}

/* An encrypted telegram every 241 s with one in clear 5 s behind it. */
static void test_next_packet(void) {
    WmbusMeter m;
    memset(&m, 0, sizeof(m));
    uint32_t t = 4294000000u; /* the tick wraps on the way */
    for(int i = 0; i < 6; i++, t += 241000) {
        hear(&m, MeterKindEncrypted, t);
        hear(&m, MeterKindClear, t + 5000);
    }
    t -= 241000; /* the last encrypted one */
    check("pair: both intervals are 241 s, not 5",
          m.interval_s[MeterKindClear] == 241 && m.interval_s[MeterKindEncrypted] == 241);
    check("after the pair: the encrypted one is next", next_is(&m, t + 10000, 241, 10));
    hear(&m, MeterKindEncrypted, t + 241000);
    check("after the encrypted one: clear in 4 s", next_is(&m, t + 242000, 241, 237));
    /* The meter stops sending in clear: never "late" while the other comes. */
    for(int i = 2; i < 6; i++) hear(&m, MeterKindEncrypted, t + 241000u * i);
    check("clear stopped: counts to the encrypted one",
          next_is(&m, t + 241000u * 5 + 100000, 241, 100));
    check("all silent: the one heard last is late",
          next_is(&m, t + 241000u * 5 + 2000000, 241, 2000));

    memset(&m, 0, sizeof(m));
    m.last_seen_tick = 1000;
    check("nothing learned", next_is(&m, 31000, 0, 30));
    m.interval_s[MeterKindClear] = 240; /* from meters.csv */
    check("saved interval", next_is(&m, 31000, 240, 30));
}

int main(void) {
    test_has_reading();
    test_takes_row();
    test_lock();
    test_next_packet();
    if(failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("all meter_kinds tests passed\n");
    return 0;
}
