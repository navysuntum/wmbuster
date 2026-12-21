/* Host-side tests for the generic OMS walker (src/protocol/wmbus_app_layer.c).
 * Records are taken from public wmbusmeters reference telegrams. */

#include "../src/protocol/wmbus_app_layer.h"

#include <stdio.h>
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

int main(void) {
    test_datetime();
    test_date_unset();
    test_lvar();
    test_invalid_bcd();
    test_real32();
    if(failures) {
        printf("%d test(s) failed\n", failures);
        return 1;
    }
    printf("all app-layer tests passed\n");
    return 0;
}
