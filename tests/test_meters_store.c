/* Host-side tests for the meters.csv codec and the CSV export rows
 * (src/app/meters_store.c). IDs and readings are synthetic. */

#include "../src/app/meters_store.h"
#include "../src/protocol/wmbus_manuf.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void check(const char* name, int ok) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if(!ok) failures++;
}

/* Replace the text of a row, its APDU kept. */
static void set_text(WmbusMeter* m, const char* text) {
    uint8_t apdu[WMBUS_APDU_MAX];
    size_t n = m->apdu_len;
    memcpy(apdu, meter_apdu(m), n);
    wmbus_meter_data_put(m, apdu, n, text);
}

static void sample(WmbusMeterCopy* c) {
    wmbus_meter_copy_init(c);
    WmbusMeter* m = &c->m;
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
    wmbus_meter_data_put(m, (const uint8_t*)"\x2F\x2F\x04\x13\x00", 5,
                         "Water meter\nNow      1,234 m3\nPath     C:\\x\n");
    m->last_seen_tick = 999;
    m->enc.heard = true;
    m->interval_s[MeterKindEncrypted] = 240;
    m->last_rtc = 1766236800u; /* 2025-12-20 13:20:00 UTC */
    rssi_hist_push(&m->rssi_hist, -73);
    meter_gaps_push(&m->gaps[MeterKindEncrypted], 1000);
    meter_gaps_push(&m->gaps[MeterKindEncrypted], 241000);
}

/* A version 1 line, as written up to 1.9.0. */
static bool parse_str(const char* s, WmbusMeterCopy* out) {
    return wmbus_meter_parse(s, strlen(s), 1, out);
}

static bool parse_v2(const char* s, WmbusMeterCopy* out) {
    return wmbus_meter_parse(s, strlen(s), 2, out);
}

static void test_round_trip(void) {
    WmbusMeterCopy a, b;
    sample(&a);
    char line[WMBUS_METER_LINE_MAX];
    size_t n = wmbus_meter_format(&a.m, line, sizeof(line));
    check("format writes a line", n > 0 && line[n - 1] == '\n' && strlen(line) == n);
    check("format: fixed fields",
          strncmp(line, "ABC,12345678,1A,07,-73,42,7A,0F,240,1766236800,2F2F041300,", 58) == 0);
    check("format: escapes", strstr(line, "1\\,234 m3,Water meter\\nNow") != NULL &&
                             strstr(line, "C:\\\\x\\n\n") != NULL);
    check("parse back", wmbus_meter_parse(line, n, WMBUS_METERS_VERSION, &b));
    check("same M / ID", b.m.manuf == a.m.manuf && b.m.id == a.m.id);
    check("same ver / med / rssi / count / ci",
          b.m.version == 0x1A && b.m.medium == 0x07 && b.m.rssi == -73 &&
          b.m.telegram_count == 42 && b.m.ci == 0x7A);
    check("driver address is the sender's", b.m.drv.manuf == a.m.manuf &&
          b.m.drv.version == a.m.version && b.m.drv.medium == a.m.medium);
    check("same flags", b.m.encrypted && b.m.decrypted_ok && b.m.have_key);
    check("same interval / last_rtc", b.m.interval_s[MeterKindEncrypted] == 240 && b.m.last_rtc == 1766236800u);
    check("same apdu", b.m.apdu_len == 5 && memcmp(meter_apdu(&b.m), "\x2F\x2F\x04\x13\x00", 5) == 0);
    check("same text", strcmp(meter_text(&b.m), "Water meter\nNow      1,234 m3\nPath     C:\\x\n") == 0);
    check("marked restored", b.m.restored && b.m.last_seen_tick == 0 && b.m.rssi_hist.len == 0 &&
                             b.m.gaps[1].len == 0 && !b.m.gaps[1].have_last);
}

static void test_max_sizes(void) {
    WmbusMeterCopy a, b;
    sample(&a);
    uint8_t apdu[WMBUS_APDU_MAX];
    char text[WMBUS_TEXT_MAX];
    for(size_t i = 0; i < sizeof(apdu); i++) apdu[i] = (uint8_t)(0xF0 + i);
    memset(text, '\\', sizeof(text) - 1);
    text[sizeof(text) - 1] = 0;
    wmbus_meter_data_put(&a.m, apdu, sizeof(apdu), text);
    a.m.rssi = -128;
    a.m.telegram_count = 0xFFFFFFFFu >> 1;
    a.m.interval_s[MeterKindEncrypted] = 0xFFFFFFFFu;
    a.m.last_rtc = 0xFFFFFFFFu;
    char line[WMBUS_METER_LINE_MAX];
    size_t n = wmbus_meter_format(&a.m, line, sizeof(line));
    check("longest line fits WMBUS_METER_LINE_MAX", n > 0);
    check("longest line parses", wmbus_meter_parse(line, n, WMBUS_METERS_VERSION, &b));
    check("max interval / last_rtc kept", b.m.interval_s[MeterKindEncrypted] == 0xFFFFFFFFu && b.m.last_rtc == 0xFFFFFFFFu);
    check("max apdu kept", b.m.apdu_len == sizeof(apdu) && memcmp(meter_apdu(&b.m), apdu, sizeof(apdu)) == 0);
    check("max text kept", strcmp(meter_text(&b.m), text) == 0);
    check("min rssi kept", b.m.rssi == -128);
}

static void test_too_small(void) {
    WmbusMeterCopy a;
    sample(&a);
    char small[40];
    check("too small buffer gives 0", wmbus_meter_format(&a.m, small, sizeof(small)) == 0 && small[0] == 0);
}

static void test_malformed(void) {
    WmbusMeterCopy m;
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
    check("minimal line", parse_str("ABC,1,0,0,0,0,0,0,,,", &m) && m.m.id == 1 &&
                          m.m.apdu_len == 0 && meter_text(&m.m)[0] == 0);
    check("CRLF tolerated", parse_str("ABC,1,0,0,0,0,0,0,,v,t\r", &m) && strcmp(meter_text(&m.m), "t") == 0);
}

static void test_versions(void) {
    WmbusMeterCopy m;
    check("v1 line: no interval", parse_str("ABC,1,0,0,0,0,0,0,,v,t", &m) &&
                                  m.m.interval_s[0] == 0 && m.m.last_rtc == 0 && strcmp(meter_text(&m.m), "t") == 0);
    check("v1 line rejected as v2", !parse_v2("ABC,1,0,0,0,0,0,0,,v,t", &m));
    check("v2 line", parse_v2("ABC,1,0,0,0,0,0,0,30,1766236800,,v,t", &m) &&
                     m.m.interval_s[MeterKindClear] == 30 && m.m.last_rtc == 1766236800u && strcmp(meter_text(&m.m), "t") == 0);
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
    WmbusMeterCopy a;
    sample(&a);
    set_text(&a.m, "Title\nNow  say \"hi\", 3\n");
    char row[128];
    size_t n = wmbus_meter_export_row(&a.m, row, sizeof(row));
    check("export row", n > 0 &&
          strcmp(row, "ABC,12345678,Water,26,-73,42,240,yes,yes,\"say \"\"hi\"\", 3\"\n") == 0);
    set_text(&a.m, "Title\nNow  3 u\n");
    a.m.encrypted = false;
    a.m.decrypted_ok = false;
    a.m.interval_s[MeterKindEncrypted] = 0;
    n = wmbus_meter_export_row(&a.m, row, sizeof(row));
    check("export row unquoted, no interval", n > 0 &&
          strcmp(row, "ABC,12345678,Water,26,-73,42,,no,no,3 u\n") == 0);
    check("export header has interval_s",
          strstr(wmbus_meter_export_header(), ",packets,interval_s,encrypted,") != NULL);
    check("export header", strncmp(wmbus_meter_export_header(), "manufacturer,id,", 16) == 0);
    char small[10];
    check("export too small gives 0", wmbus_meter_export_row(&a.m, small, sizeof(small)) == 0);
}

/* The interval of the kind shown is saved; the other one is the fallback. */
static void test_kinds(void) {
    WmbusMeterCopy a, b;
    char line[WMBUS_METER_LINE_MAX];
    sample(&a);
    a.m.encrypted = a.m.decrypted_ok = a.m.have_key = false;
    a.m.enc.heard = true;
    a.m.interval_s[MeterKindClear] = 236;
    size_t n = wmbus_meter_format(&a.m, line, sizeof(line));
    check("both kinds: flag 08", strstr(line, ",7A,08,236,") != NULL);
    check("both kinds: parse", wmbus_meter_parse(line, n, WMBUS_METERS_VERSION, &b));
    check("both kinds: kept", !b.m.encrypted && b.m.enc.heard && b.m.enc.mode == 0 &&
                              b.m.interval_s[MeterKindClear] == 236 &&
                              b.m.interval_s[MeterKindEncrypted] == 0);
    a.m.interval_s[MeterKindClear] = 0;
    check("interval falls back to the other kind", wmbus_meter_interval(&a.m) == 240);
    check("old locked row: encrypted heard",
          parse_v2("ABC,1,0,0,0,0,0,1,30,0,,v,t", &b) && b.m.enc.heard && b.m.encrypted &&
              b.m.interval_s[MeterKindEncrypted] == 30);
    check("old clear row: none heard", parse_v2("ABC,1,0,0,0,0,0,0,30,0,,v,t", &b) && !b.m.enc.heard);
}

int main(void) {
    test_kinds();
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
