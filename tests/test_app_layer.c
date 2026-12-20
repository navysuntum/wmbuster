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

int main(void) {
    test_datetime();
    test_date_unset();
    if(failures) {
        printf("%d test(s) failed\n", failures);
        return 1;
    }
    printf("all app-layer tests passed\n");
    return 0;
}
