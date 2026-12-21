/* Host-side tests for the generic OMS walker (src/protocol/wmbus_app_layer.c).
 * Records are taken from public wmbusmeters reference telegrams. */

#include "../src/protocol/wmbus_app_layer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void check(const char* name, int ok) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if(!ok) failures++;
}

static void render(const uint8_t* apdu, size_t len, char* out, size_t cap) {
    wmbus_app_render(apdu, len, out, cap);
}

static void test_datetime(void) {
    char out[256];

    /* VIF 0x6D, 6 bytes ("type I"): record from wmbusmeters
     * drivers/src/hagersmoke.xmq, meter_datetime 2025-11-09 15:27:40. */
    static const uint8_t type_i[] = {
        0x2F, 0x2F, 0x06, 0x6D, 0x28, 0x1B, 0x0F, 0x29, 0x3B, 0x00,
    };
    render(type_i, sizeof(type_i), out, sizeof(out));
    check("type I datetime with seconds",
          strstr(out, "DateTime  2025-11-09 15:27:40\n") != NULL);

    /* Whole APDU of wmbusmeters drivers/src/joyh100.xmq test 2 (JOY,0C,08),
     * decrypted with that test's published key: type I DateTime as plain
     * DIF 06 (no DIFE, storage 0), year 26 split over day and month bytes.
     * Upstream: meter_datetime 2026-08-10 12:06:42, flow 28.86 C. */
    static const uint8_t joyh100[] = {
        0x06, 0x6D, 0x2A, 0x06, 0x0C, 0x4A, 0x38, 0x00, 0x0B, 0x6E, 0x00, 0x00,
        0x00, 0x42, 0x6C, 0x21, 0x31, 0x4B, 0x6E, 0x00, 0x00, 0x00, 0x0A, 0x59,
        0x86, 0x28, 0x0A, 0x5D, 0x99, 0x28, 0x82, 0x01, 0x6C, 0x00, 0x00, 0xC2,
        0x01, 0x6C, 0x00, 0x00, 0x81, 0x02, 0xFD, 0x17, 0x00, 0x2F,
    };
    render(joyh100, sizeof(joyh100), out, sizeof(out));
    check("joyh100 type I datetime",
          strstr(out, "DateTime  2026-08-10 12:06:42\n") != NULL);
    check("joyh100 records after the datetime",
          strstr(out, "FlowTemp  28.86 C\n") != NULL);

    /* VIF 0x6D, 4 bytes ("type F"): record from wmbusmeters
     * drivers/src/hcae2.xmq (T1Short), meter_datetime 2026-05-05 20:36. */
    static const uint8_t type_f[] = { 0x04, 0x6D, 0x24, 0x34, 0x45, 0x35 };
    render(type_f, sizeof(type_f), out, sizeof(out));
    check("type F datetime unchanged",
          strstr(out, "DateTime  2026-05-05 20:36\n") != NULL);
}

static void test_date_unset(void) {
    char out[256];

    /* 326CFFFF (error date, not set) from wmbusmeters drivers/src/
     * qcaloric.xmq MyElement1, where error_date is "": no Date row. */
    static const uint8_t unset[] = { 0x42, 0x6C, 0x5F, 0x2C, 0x32, 0x6C, 0xFF, 0xFF };
    render(unset, sizeof(unset), out, sizeof(out));
    check("type G date 2018-12-31", strstr(out, "Date  2018-12-31\n") != NULL);
    check("type G FFFF date skipped", strstr(out, "2127") == NULL);
}

static void test_lvar(void) {
    char out[256];

    /* wmbusmeters #2146: LVAR E2 is binary of 2 bytes, not 34: the walk
     * must continue with the record after it (synthetic tail: 01 13 07). */
    static const uint8_t bin[] = { 0xCD, 0x01, 0x6D, 0xE2, 0x03, 0x30, 0x01, 0x13, 0x07 };
    render(bin, sizeof(bin), out, sizeof(out));
    check("lvar E2 binary shown as hex", strstr(out, "DateTime  3003\n") != NULL);
    check("lvar E2 walk continues", strstr(out, "Volume  0.007 m^3\n") != NULL);

    /* 0x03 chars of ASCII (LSB first), then a record. */
    static const uint8_t txt[] = { 0x0D, 0x13, 0x03, 'C', 'B', 'A', 0x01, 0x13, 0x07 };
    render(txt, sizeof(txt), out, sizeof(out));
    check("lvar text", strstr(out, "ABC") != NULL);
    check("lvar text walk continues", strstr(out, "Volume  0.007 m^3\n") != NULL);

    static const uint8_t pos[] = { 0x0D, 0x13, 0xC2, 0x34, 0x12, 0x01, 0x13, 0x07 };
    render(pos, sizeof(pos), out, sizeof(out));
    check("lvar C2 positive bcd", strstr(out, "Volume  1.234 m^3\n") != NULL);
    check("lvar C2 walk continues", strstr(out, "Volume  0.007 m^3\n") != NULL);

    static const uint8_t neg[] = { 0x0D, 0x13, 0xD2, 0x34, 0x12 };
    render(neg, sizeof(neg), out, sizeof(out));
    check("lvar D2 negative bcd", strstr(out, "Volume  -1.234 m^3\n") != NULL);

    /* F0-FF are reserved: the walk stops, nothing after is read. */
    static const uint8_t rsv[] = { 0x0D, 0x13, 0xF0, 0x01, 0x13, 0x07 };
    render(rsv, sizeof(rsv), out, sizeof(out));
    check("lvar reserved stops the walk", strstr(out, "Volume") == NULL);
}

static void test_invalid_bcd(void) {
    char out[256];

    /* wmbusmeters #2192: AA AA AA AA is "no value", not 0 or a number. */
    static const uint8_t aa[] = { 0x0C, 0x13, 0xAA, 0xAA, 0xAA, 0xAA, 0x01, 0x13, 0x07 };
    render(aa, sizeof(aa), out, sizeof(out));
    check("bcd AAAAAAAA gives no value", strstr(out, "Volume  0 ") == NULL &&
          strstr(out, "Volume  1010") == NULL && strstr(out, "Volume  \n") == NULL);
    check("bcd AAAAAAAA walk continues", strstr(out, "Volume  0.007 m^3\n") != NULL);
    check("bcd AAAAAAAA exactly one row",
          strstr(strstr(out, "Volume") + 1, "Volume") == NULL);

    static const uint8_t lo[] = { 0x0A, 0x13, 0x1B, 0x00 };
    render(lo, sizeof(lo), out, sizeof(out));
    check("bcd bad low nibble gives no value", strstr(out, "Volume") == NULL);

    static const uint8_t minus[] = { 0x0A, 0x13, 0x34, 0xF2 };
    render(minus, sizeof(minus), out, sizeof(out));
    check("bcd leading F stays the minus sign", strstr(out, "Volume  -0.234 m^3\n") != NULL);
}

static void test_real32(void) {
    char out[256];

    /* DIF 05 (32-bit real) 1.5f, VIF 16 (m3, 10^0), then a record. */
    static const uint8_t real[] = { 0x05, 0x16, 0x00, 0x00, 0xC0, 0x3F, 0x01, 0x13, 0x07 };
    render(real, sizeof(real), out, sizeof(out));
    check("real32 value", strstr(out, "Volume  1.500 m^3\n") != NULL);
    check("real32 walk continues", strstr(out, "Volume  0.007 m^3\n") != NULL);

    /* VIF 13 is 10^-3: 1500.0f -> 1.5 */
    static const uint8_t scaled[] = { 0x05, 0x13, 0x00, 0x80, 0xBB, 0x44 };
    render(scaled, sizeof(scaled), out, sizeof(out));
    check("real32 scaled by the VIF exponent", strstr(out, "Volume  1.500 m^3\n") != NULL);
}

static void test_vif_gateway(void) {
    char out[256];

    /* Gateway-added records (wmbusmeters #2141): RF level FD 71 as signed
     * dBm, actuality duration VIF 74 in seconds. Synthetic values. */
    static const uint8_t rf[] = { 0x01, 0xFD, 0x71, 0xB5 }; /* 0xB5 = -75 */
    render(rf, sizeof(rf), out, sizeof(out));
    check("FD 71 RF level signed dBm", strstr(out, "RfLevel  -75 dBm\n") != NULL);

    static const uint8_t rf0[] = { 0x01, 0xFD, 0x71, 0x00 };
    render(rf0, sizeof(rf0), out, sizeof(out));
    check("FD 71 RF level 0 dBm is kept", strstr(out, "RfLevel  0 dBm\n") != NULL);

    static const uint8_t act[] = { 0x02, 0x74, 0x2C, 0x01 }; /* 300 */
    render(act, sizeof(act), out, sizeof(out));
    check("VIF 74 actuality duration seconds", strstr(out, "Actuality  300 s\n") != NULL);

    static const uint8_t actm[] = { 0x01, 0x75, 0x05 };
    render(actm, sizeof(actm), out, sizeof(out));
    check("VIF 75 actuality duration minutes", strstr(out, "Actuality  5 min\n") != NULL);

    static const uint8_t ont[] = { 0x04, 0x22, 0x10, 0x00, 0x00, 0x00 };
    render(ont, sizeof(ont), out, sizeof(out));
    check("VIF 22 on time hours", strstr(out, "OnTime  16 h\n") != NULL);

    static const uint8_t bat[] = { 0x02, 0xFD, 0x74, 0x6D, 0x01 };
    render(bat, sizeof(bat), out, sizeof(out));
    check("FD 74 remaining battery unchanged", strstr(out, "BatteryDays  365 d\n") != NULL);
}

/* Offset audit (rtl_433 #3597/#3657): walk exactly sized heap copies so
 * ASan / UBSan see any read past the end or any overflow. */
static size_t walk_exact(const uint8_t* src, size_t n) {
    uint8_t* h = malloc(n ? n : 1);
    char out[256];
    memcpy(h, src, n);
    size_t r = wmbus_app_render(h, n, out, sizeof(out));
    (void)wmbus_app_parse(h, n, NULL, NULL);
    free(h);
    return r;
}

static void test_bounds(void) {
    uint8_t buf[255];

    /* 255 bytes of DIF extension bytes: the DIFE chain ends at the buffer. */
    memset(buf, 0x80, sizeof(buf));
    walk_exact(buf, sizeof(buf));
    check("255 DIF extension bytes", 1);

    memset(buf, 0xFF, sizeof(buf));
    walk_exact(buf, sizeof(buf));
    check("255 bytes of 0xFF", 1);

    /* DIF, DIFE chain, then VIF extension chain, all ending in 0x80+. */
    buf[0] = 0x84;
    memset(buf + 1, 0x80, 100);
    buf[101] = 0x13;
    memset(buf + 102, 0xFD, 100);
    walk_exact(buf, 202);
    check("long DIFE and VIFE chains", 1);

    /* Plain-text VIF claiming 255 bytes, and one that fits. */
    static const uint8_t txt[] = { 0x01, 0xFC, 0xFF, 'a', 'b' };
    walk_exact(txt, sizeof(txt));
    static const uint8_t txt2[] = { 0x01, 0x7C, 0x03, 'c', 'b', 'a', 0x07, 0x01, 0x13, 0x07 };
    char out[256];
    render(txt2, sizeof(txt2), out, sizeof(out));
    check("plain-text VIF then a record", strstr(out, "abc  7 \n") != NULL);
    check("plain-text VIF claims more than the buffer", 1);

    /* Long plain text: all of it is skipped, the next record is found. */
    uint8_t lt[40];
    size_t n = 0;
    lt[n++] = 0x01; lt[n++] = 0x7C; lt[n++] = 20;
    for(int k = 0; k < 20; k++) lt[n++] = (uint8_t)('a' + k);
    lt[n++] = 0x07; lt[n++] = 0x01; lt[n++] = 0x13; lt[n++] = 0x07;
    render(lt, n, out, sizeof(out));
    check("20-char plain-text VIF skipped whole", strstr(out, "Volume  0.007 m^3\n") != NULL);

    /* 15-byte BCD LVAR is more digits than an int64_t holds: no value. */
    uint8_t lb[40];
    n = 0;
    lb[n++] = 0x0D; lb[n++] = 0x13; lb[n++] = 0xCF;
    for(int k = 0; k < 15; k++) lb[n++] = 0x99;
    walk_exact(lb, n);
    render(lb, n, out, sizeof(out));
    check("15-byte LVAR BCD gives no value", strstr(out, "Volume") == NULL);

    /* 8-byte signed integer with the top bit set. */
    static const uint8_t i64[] = { 0x07, 0x13, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x8F };
    walk_exact(i64, sizeof(i64));
    check("8-byte integer, top bit set", 1);

    /* Every truncation of a mixed buffer. */
    static const uint8_t mix[] = {
        0x84, 0x80, 0x40, 0x13, 0x07, 0x00, 0x00, 0x0D, 0x7C, 0x02, 'b', 'a', 0xC2, 0x34,
        0x12, 0x02, 0xFD, 0x71, 0xB5, 0x00, 0x06, 0x6D, 0x28, 0x1B, 0x0F, 0x29, 0x3B, 0x00,
        0x05, 0x13, 0x00, 0x00, 0xC0, 0x3F, 0x0F, 0x01, 0x02,
    };
    for(size_t k = 0; k <= sizeof(mix); k++) walk_exact(mix, k);
    check("every truncation of a mixed buffer", 1);
}

int main(void) {
    test_datetime();
    test_date_unset();
    test_lvar();
    test_invalid_bcd();
    test_real32();
    test_vif_gateway();
    test_bounds();
    if(failures) {
        printf("%d test(s) failed\n", failures);
        return 1;
    }
    printf("all app-layer tests passed\n");
    return 0;
}
