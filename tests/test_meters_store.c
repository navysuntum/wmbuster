/* Host-side tests for the meters.csv codec and the CSV export rows
 * (src/app/meters_store.c). IDs and readings are synthetic. */

#include "../src/app/meters_store.h"
#include "../src/drivers/engine/driver.h"
#include "../src/protocol/wmbus_compact.h"
#include "../src/protocol/wmbus_manuf.h"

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

static void sample(WmbusMeter* m) {
    memset(m, 0, sizeof(*m));
    wmbus_manuf_encode("ABC", &m->manuf);
    m->id = 0x12345678;
    m->version = 0x1A;
    m->medium = 0x07;
    m->rssi = -73;
    m->telegram_count = 42;
    m->ci = 0x7A;
    m->encrypted = true;
    m->decrypted_ok = true;
    m->have_key = true;
    m->apdu_len = 5;
    memcpy(m->apdu, "\x2F\x2F\x04\x13\x00", 5);
    strcpy(m->last_value, "1,234 m3");
    strcpy(m->text, "Water meter\nNow      1,234 m3\nPath     C:\\x\n");
    m->last_seen_tick = 999;
    m->interval_s = 240;
    m->last_rtc = 1766236800u; /* 2025-12-20 13:20:00 UTC */
    rssi_hist_push(&m->rssi_hist, -73);
    meter_gaps_push(&m->gaps, 1000);
    meter_gaps_push(&m->gaps, 241000);
}

/* A version 1 line, as written up to 1.9.0. */
static bool parse_str(const char* s, WmbusMeter* out) {
    return wmbus_meter_parse(s, strlen(s), 1, out);
}

static bool parse_v2(const char* s, WmbusMeter* out) {
    return wmbus_meter_parse(s, strlen(s), 2, out);
}

static void test_round_trip(void) {
    WmbusMeter a, b;
    sample(&a);
    char line[WMBUS_METER_LINE_MAX];
    size_t n = wmbus_meter_format(&a, line, sizeof(line));
    check("format writes a line", n > 0 && line[n - 1] == '\n' && strlen(line) == n);
    check("format: fixed fields",
          strncmp(line, "ABC,12345678,1A,07,-73,42,7A,07,240,1766236800,2F2F041300,", 58) == 0);
    check("format: escapes", strstr(line, "1\\,234 m3,Water meter\\nNow") != NULL &&
                             strstr(line, "C:\\\\x\\n\n") != NULL);
    check("parse back", wmbus_meter_parse(line, n, WMBUS_METERS_VERSION, &b));
    check("same M / ID", b.manuf == a.manuf && b.id == a.id);
    check("same ver / med / rssi / count / ci",
          b.version == 0x1A && b.medium == 0x07 && b.rssi == -73 &&
          b.telegram_count == 42 && b.ci == 0x7A);
    check("same flags", b.encrypted && b.decrypted_ok && b.have_key);
    check("same interval / last_rtc", b.interval_s == 240 && b.last_rtc == 1766236800u);
    check("same apdu", b.apdu_len == 5 && memcmp(b.apdu, a.apdu, 5) == 0);
    check("same value", strcmp(b.last_value, a.last_value) == 0);
    check("same text", strcmp(b.text, a.text) == 0);
    check("marked restored", b.restored && b.last_seen_tick == 0 && b.rssi_hist.len == 0 &&
                             b.gaps.len == 0 && !b.gaps.have_last);
}

static void test_max_sizes(void) {
    WmbusMeter a, b;
    sample(&a);
    a.apdu_len = sizeof(a.apdu);
    for(size_t i = 0; i < sizeof(a.apdu); i++) a.apdu[i] = (uint8_t)(0xF0 + i);
    memset(a.last_value, ',', sizeof(a.last_value) - 1);
    a.last_value[sizeof(a.last_value) - 1] = 0;
    memset(a.text, '\\', sizeof(a.text) - 1);
    a.text[sizeof(a.text) - 1] = 0;
    a.rssi = -128;
    a.telegram_count = 0xFFFFFFFFu >> 1;
    a.interval_s = 0xFFFFFFFFu;
    a.last_rtc = 0xFFFFFFFFu;
    char line[WMBUS_METER_LINE_MAX];
    size_t n = wmbus_meter_format(&a, line, sizeof(line));
    check("longest line fits WMBUS_METER_LINE_MAX", n > 0);
    check("longest line parses", wmbus_meter_parse(line, n, WMBUS_METERS_VERSION, &b));
    check("max interval / last_rtc kept", b.interval_s == 0xFFFFFFFFu && b.last_rtc == 0xFFFFFFFFu);
    check("max apdu kept", b.apdu_len == sizeof(a.apdu) && memcmp(b.apdu, a.apdu, sizeof(a.apdu)) == 0);
    check("max text kept", strcmp(b.text, a.text) == 0 && strcmp(b.last_value, a.last_value) == 0);
    check("min rssi kept", b.rssi == -128);
}

static void test_too_small(void) {
    WmbusMeter a;
    sample(&a);
    char small[40];
    check("too small buffer gives 0", wmbus_meter_format(&a, small, sizeof(small)) == 0 && small[0] == 0);
}

static void test_malformed(void) {
    WmbusMeter m;
    check("empty", !parse_str("", &m));
    check("too few fields", !parse_str("ABC,12345678,1A,07,-73,42,7A,07,,", &m));
    check("too many fields", !parse_str("ABC,12345678,1A,07,-73,42,7A,07,,v,t,x", &m));
    check("bad manufacturer", !parse_str("AB,12345678,1A,07,-73,42,7A,07,,v,t", &m));
    check("bad id", !parse_str("ABC,1234567G,1A,07,-73,42,7A,07,,v,t", &m));
    check("id too long", !parse_str("ABC,123456789,1A,07,-73,42,7A,07,,v,t", &m));
    check("rssi out of range", !parse_str("ABC,12345678,1A,07,-200,42,7A,07,,v,t", &m));
    check("odd apdu hex", !parse_str("ABC,12345678,1A,07,-73,42,7A,07,2F2,v,t", &m));
    check("bad escape", !parse_str("ABC,12345678,1A,07,-73,42,7A,07,,v\\q,t", &m));
    check("value too long", !parse_str("ABC,12345678,1A,07,-73,42,7A,07,,"
                                       "0123456789012345678901234567890123,t", &m));
    check("minimal line", parse_str("ABC,1,0,0,0,0,0,0,,,", &m) && m.id == 1 &&
                          m.apdu_len == 0 && m.text[0] == 0);
    check("CRLF tolerated", parse_str("ABC,1,0,0,0,0,0,0,,v,t\r", &m) && strcmp(m.text, "t") == 0);
}

static void test_versions(void) {
    WmbusMeter m;
    check("v1 line: no interval", parse_str("ABC,1,0,0,0,0,0,0,,v,t", &m) &&
                                  m.interval_s == 0 && m.last_rtc == 0 && strcmp(m.text, "t") == 0);
    check("v1 line rejected as v2", !parse_v2("ABC,1,0,0,0,0,0,0,,v,t", &m));
    check("v2 line", parse_v2("ABC,1,0,0,0,0,0,0,30,1766236800,,v,t", &m) &&
                     m.interval_s == 30 && m.last_rtc == 1766236800u && strcmp(m.text, "t") == 0);
    check("v2 bad interval", !parse_v2("ABC,1,0,0,0,0,0,0,-5,0,,v,t", &m));
    check("v2 interval overflow", !parse_v2("ABC,1,0,0,0,0,0,0,4294967296,0,,v,t", &m));
    check("v2 empty last_rtc", !parse_v2("ABC,1,0,0,0,0,0,0,30,,,v,t", &m));
    check("unknown version", !wmbus_meter_parse("ABC,1,0,0,0,0,0,0,,v,t", 22, 3, &m));

    const char* h1 = "# wM-Buster meters v1";
    const char* h2 = "# wM-Buster meters v2";
    check("header v1", wmbus_meters_header_version(h1, strlen(h1)) == 1);
    check("header v2", wmbus_meters_header_version(h2, strlen(h2)) == 2);
    check("header written is current",
          wmbus_meters_header_version(WMBUS_METERS_HEADER, strlen(WMBUS_METERS_HEADER)) ==
              WMBUS_METERS_VERSION);
    check("other comment is v1", wmbus_meters_header_version("# note", 6) == 1);
}

static void test_export(void) {
    WmbusMeter a;
    sample(&a);
    strcpy(a.last_value, "say \"hi\", 3");
    char row[128];
    size_t n = wmbus_meter_export_row(&a, row, sizeof(row));
    check("export row", n > 0 &&
          strcmp(row, "ABC,12345678,Water,26,-73,42,240,yes,yes,\"say \"\"hi\"\", 3\"\n") == 0);
    strcpy(a.last_value, "3 u");
    a.encrypted = false;
    a.decrypted_ok = false;
    a.interval_s = 0;
    n = wmbus_meter_export_row(&a, row, sizeof(row));
    check("export row unquoted, no interval", n > 0 &&
          strcmp(row, "ABC,12345678,Water,26,-73,42,,no,no,3 u\n") == 0);
    check("export header has interval_s",
          strstr(wmbus_meter_export_header(), ",packets,interval_s,encrypted,") != NULL);
    check("export header", strncmp(wmbus_meter_export_header(), "manufacturer,id,", 16) == 0);
    char small[10];
    check("export too small gives 0", wmbus_meter_export_row(&a, small, sizeof(small)) == 0);
}

/* The texts without values come from the code that writes them, so a change
 * of wording there fails here. */
static void test_has_reading(void) {
    WmbusMeter m;
    sample(&m);
    check("reading: decrypted", wmbus_meter_has_reading(&m));
    m.encrypted = m.decrypted_ok = false;
    check("reading: in clear", wmbus_meter_has_reading(&m));
    m.encrypted = true;
    check("no reading: locked", !wmbus_meter_has_reading(&m));
    memset(&m, 0, sizeof(m));
    check("no reading: new row", !wmbus_meter_has_reading(&m));

    static const uint8_t vol[] = {0x04, 0x13, 0x39, 0x30, 0x00, 0x00};
    WmbusDecodeCtx ctx = {.manuf = 0x0443, .medium = 0x07, .ci = 0x78,
                          .apdu = vol, .apdu_len = sizeof(vol)};
    wmbus_engine_decode_ctx(&ctx, m.text, sizeof(m.text));
    check("reading: OMS records", wmbus_meter_has_reading(&m));
    ctx.ci = 0xA2;
    wmbus_engine_decode_ctx(&ctx, m.text, sizeof(m.text));
    check("no reading: proprietary dump", !wmbus_meter_has_reading(&m));
    ctx.ci = 0x78;
    ctx.apdu_len = 0;
    wmbus_engine_decode_ctx(&ctx, m.text, sizeof(m.text));
    check("no reading: no decoder", !wmbus_meter_has_reading(&m));
    for(int r = WmbusCompactUnknownFormat; r <= WmbusCompactMalformed; r++) {
        wmbus_compact_render_fail((WmbusCompactResult)r, 0x0443, 0x07, 0x1234,
                                  m.text, sizeof(m.text));
        check("no reading: failed compact frame", !wmbus_meter_has_reading(&m));
    }
}

int main(void) {
    test_has_reading();
    test_round_trip();
    test_max_sizes();
    test_too_small();
    test_malformed();
    test_versions();
    test_export();
    if(failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("all meters_store tests passed\n");
    return 0;
}
