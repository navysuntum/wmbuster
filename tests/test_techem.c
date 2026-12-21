/* Host-side regression test for Techem routing and decoding.
 *
 * Every frame goes through `wmbus_link_parse` and the real registry
 * lookup in `wmbus_engine_decode_ctx`, so a transposed (M, V, T) row
 * fails here, unlike tests that call a driver's decode directly.
 *
 * Telegrams are the public wmbusmeters reference telegrams from
 * `drivers/src/{mkradio3,mkradio4,mkradio3a,compact5,vario451,
 * fhkvdataiii,tsd2}.xmq` (upstream `mvt = MFCT,VER,TYPE`), plus
 * synthetic frames with zeroed IDs. */

#include "../src/drivers/engine/driver.h"
#include "../src/protocol/wmbus_app_layer.h"
#include "../src/protocol/wmbus_link.h"
#include "../src/protocol/wmbus_medium.h"

#include <stdio.h>
#include <string.h>

extern const WmbusDriver wmbus_drv_techem_fhkv;
extern const WmbusDriver wmbus_drv_techem_mkradio3;
extern const WmbusDriver wmbus_drv_techem_mkradio4;
extern const WmbusDriver wmbus_drv_techem_compact5;
extern const WmbusDriver wmbus_drv_techem_vario;
extern const WmbusDriver wmbus_drv_techem_smoke;
extern const WmbusDriver wmbus_drv_techem_tsd2;
extern const WmbusDriver wmbus_drv_techem_mkradio4a;
extern const WmbusDriver wmbus_drv_techem_mkradio3a;

/* Same relative order as src/drivers/engine/registry.c. */
const WmbusDriver* const wmbus_engine_registry[] = {
    &wmbus_drv_techem_fhkv,
    &wmbus_drv_techem_mkradio3,
    &wmbus_drv_techem_mkradio4,
    &wmbus_drv_techem_mkradio4a,
    &wmbus_drv_techem_compact5,
    &wmbus_drv_techem_vario,
    &wmbus_drv_techem_tsd2,
    &wmbus_drv_techem_smoke,
    &wmbus_drv_techem_mkradio3a,
};
const size_t wmbus_engine_registry_len =
    sizeof(wmbus_engine_registry) / sizeof(wmbus_engine_registry[0]);

static int hex2nyb(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static size_t hex2bin(const char* s, uint8_t* out, size_t cap) {
    size_t n = 0;
    while(*s && n < cap) {
        if(*s == '_' || *s == ' ') { s++; continue; }
        int hi = hex2nyb(*s++); if(hi < 0) break;
        int lo = hex2nyb(*s++); if(lo < 0) break;
        out[n++] = (uint8_t)((hi << 4) | lo);
    }
    return n;
}

/* Decode a full link frame through the registry and check that every
 * `want` substring is present and `forbid` (if set) is absent. */
static int run(const char* name, const char* hex,
               const char* const* want, const char* forbid) {
    uint8_t fr[300];
    size_t flen = hex2bin(hex, fr, sizeof(fr));
    WmbusLinkFrame link;
    if(!wmbus_link_parse(fr, flen, &link)) {
        printf("FAIL %s: link parse failed\n", name);
        return 1;
    }
    WmbusDecodeCtx ctx;
    wmbus_engine_ctx_init(&ctx, &link, link.ci, link.apdu, link.apdu_len);
    char out[1024] = {0};
    wmbus_engine_decode_ctx(&ctx, out, sizeof(out));
    int fail = 0;
    for(; *want; want++) {
        if(!strstr(out, *want)) {
            printf("FAIL %s: missing '%s'\n", name, *want);
            fail = 1;
        }
    }
    if(forbid && strstr(out, forbid)) {
        printf("FAIL %s: unexpected '%s'\n", name, forbid);
        fail = 1;
    }
    printf("%s %s\n", fail ? "FAIL" : "ok  ", name);
    if(fail) printf("%s\n", out);
    return fail;
}

/* The generic walker must emit "Label  Value" rows (no colon) with a
 * correctly scaled volume flow. Synthetic record: DIF 0x02 (16-bit
 * int), VIF 0x3B (volume flow, 10^-3 m^3/h), data 0x01F4 = 500. */
static int test_walker_volflow(void) {
    uint8_t apdu[] = { 0x02, 0x3B, 0xF4, 0x01 };
    char out[128] = {0};
    wmbus_app_render(apdu, sizeof(apdu), out, sizeof(out));
    int fail = strcmp(out, "VolFlow  0.5 m^3/h\n") != 0;
    printf("%s walker volflow\n", fail ? "FAIL" : "ok  ");
    if(fail) printf("got '%s'\n", out);
    return fail;
}

int main(void) {
    int fails = 0;
    fails += test_walker_volflow();

    /* mkradio3.xmq: TCH,74,62 (version 0x74, warm water). total 13.8,
     * target 8.9. Before the MVT fix this missed the driver and the
     * walker printed a 13-digit record. */
    fails += run("mkradio3 warm water",
        "2F446850313233347462A2_069F255900B029310000000306060906030609070606050509050505050407040605070500",
        (const char* const[]){ "Techem warm water\n", "Now    13.8 m3", "Last   8.9 m3", NULL },
        "VolFlow");

    /* mkradio4.xmq: TCH,95,62. total 0.4, target 0.1. */
    fails += run("mkradio4 warm water",
        "2F446850200141029562A2_06702901006017030004000300000000000000000000000000000000000000000000000000",
        (const char* const[]){ "Techem warm water\n", "Now    0.4 m3", "Last   0.1 m3", NULL },
        NULL);

    /* Synthetic: the mkradio4 payload with medium 0x72 (cold water) and
     * with a medium no heading names. */
    fails += run("mkradio4 cold water",
        "2F446850200141029572A2_06702901006017030004000300000000000000000000000000000000000000000000000000",
        (const char* const[]){ "Techem cold water\n", "Now    0.4 m3", NULL },
        NULL);
    fails += run("mkradio3 cold water",
        "2F446850313233347472A2_069F255900B029310000000306060906030609070606050509050505050407040605070500",
        (const char* const[]){ "Techem cold water\n", "Now    13.8 m3", NULL },
        NULL);

    /* mkradio3a.xmq: TCH,50,72 (cold water). target 9.3 m3. */
    fails += run("mkradio3a cold water",
        "36446850420656625072A2_0C007C3110250000293400373A002E38000E15002F37003A39003835002F24003930001D2500312500162900",
        (const char* const[]){ "Techem MK-Radio 3a\n", NULL },
        NULL);

    /* compact5.xmq: TCH,45,43. total 495, current 120, previous 375 kWh. */
    fails += run("compact5 heat",
        "36446850626262624543A1_009F2777010060780000000A000000000000000000000000000000000000000000000000A0400000B4010000",
        (const char* const[]){ "Techem compact heat\n", "Total  495 kWh",
                               "Period 120 kWh", "Last   375 kWh", NULL },
        NULL);

    /* vario451.xmq: TCH,27,C3. total 6371.67, current 2729.44,
     * previous 3642.22 kWh (raw GJ x 1000 = 13112 / 9826). */
    fails += run("vario451 heat",
        "374468506549235827C3A2_129F25383300A8622600008200800A2AF862115175552877A36F26C9AB1CB24400000004000000000004908002",
        (const char* const[]){ "Techem Vario heat\n", "Total  6371 kWh",
                               "Period 2729 kWh", "Last   3642 kWh",
                               "LastGJ 13.11", NULL },
        NULL);

    /* fhkvdataiii.xmq: TCH,69,80. current 131, previous 1026. */
    fails += run("fhkvdataiii hca",
        "34446850226677116980A0119F27020480048300C408F709143C003D341A2B0B2A0707000000000000062D114457563D71A1850000",
        (const char* const[]){ "Techem FHKV HCA\n", "Now    131 u", "Prev   1026 u", NULL },
        NULL);

    /* tsd2.xmq: TCH,76,F0. */
    fails += run("tsd2 smoke",
        "294468506935639176F0A0_009F2782290060822900000401D6311AF93E1BF93E008DC3009ED4000FE500",
        (const char* const[]){ "Techem TSD2 smoke\n", "Status  OK\n",
                               "Prev    2019-12-31\n", NULL },
        NULL);
    fails += run("tsd2 smoke alarm",
        "294468506935639176F0A0_019F2782290060822900000401D6311AF93E1BF93E008DC3009ED4000FE500",
        (const char* const[]){ "Status  SMOKE\n", NULL }, NULL);
    fails += run("tsd2 defect",
        "294468506935639176F0A0_809F2782290060822900000401D6311AF93E1BF93E008DC3009ED4000FE580",
        (const char* const[]){ "Status  DEFECT\n", NULL }, NULL);
    fails += run("tsd2 unknown status",
        "294468506935639176F0A0_719F2782290060822900000401D6311AF93E1BF93E008DC3009ED4000FE500",
        (const char* const[]){ "Status  STATUS_71\n", NULL }, NULL);

    /* mkradio4a.xmq (HYD,fe,06): OMS, claimed by its own driver and
     * decoded by the walker (target_m3 16.1, target_date 2021-12-31),
     * not by the fixed-offset water decoder. */
    {
        const char* hex = "4B44685036494600953772253895662423FE064E0030052F2F_4315A10000426CBF2C0F542CF2DD8BEC869511B2DB8301C3ABA390FB4FDB6F1144DA1F3897DD55F2AD0D194F68510FF8FADFB9";
        uint8_t fr[300];
        WmbusLinkFrame link;
        size_t flen = hex2bin(hex, fr, sizeof(fr));
        int bad = !wmbus_link_parse(fr, flen, &link) ||
                  wmbus_engine_find(link.M, link.version, link.medium) !=
                      &wmbus_drv_techem_mkradio4a;
        printf("%s mkradio4a claimed by techem-mkradio4a\n", bad ? "FAIL" : "ok  ");
        fails += bad;
    }
    fails += run("mkradio4a walker",
        "4B44685036494600953772253895662423FE064E0030052F2F_4315A10000426CBF2C0F542CF2DD8BEC869511B2DB8301C3ABA390FB4FDB6F1144DA1F3897DD55F2AD0D194F68510FF8FADFB9",
        (const char* const[]){ "Volume  16.1 m^3\n", "Date  2021-12-31\n", NULL },
        "Techem MK-Radio4 water");

    /* Synthetic: the vario451.xmq payload under TCH,17,43 with a zeroed
     * ID. This (V, T) pair carries the same CI=A2 layout. */
    fails += run("vario 17,43 heat",
        "374468500000000017" "43" "A2" "129F25383300A8622600008200800A2AF862115175552877A36F26C9AB1CB24400000004000000000004908002",
        (const char* const[]){ "Techem Vario heat\n", "Total  6371 kWh",
                               "Period 2729 kWh", "Last   3642 kWh", NULL },
        NULL);

    /* Synthetic: prev = curr = 3 raw. Rounding each part gives 0 + 0;
     * one division gives 30 / 18 = 1 kWh. */
    fails += run("vario total single division",
        "374468500000000017" "43" "A2" "129F25" "0300" "00A8" "0300" "00",
        (const char* const[]){ "Total  1 kWh\n", "Period 0 kWh\n",
                               "Last   0 kWh\n", NULL },
        NULL);

    /* vario451mid.xmq: TCH,17,04 is ELL + AFL + DIF/VIF, not CI=A2. The
     * A2 decoder used to read it as 7983 kWh (upstream: 18377 kWh); it
     * must come out as a hex dump until AFL frames are supported. */
    fails += run("vario451mid not A2",
        "734468501204439417048c0084900f002c2536700000B767B64527c50ac67a33005007102f2f8404062846000082046c9f2c8d04861f1e72fe00000000000000000000000000000000000000000000000000000000440600000000426cffff0406c94700002f2f2f2f2f2f2f2f2f2f2f2f2f2f2f",
        (const char* const[]){ "Techem Vario heat\n", "Hex00", NULL },
        "kWh");

    /* Synthetic: a Techem warm-water frame with a version no driver
     * knows (0x52) and proprietary CI 0xA2. The payload starts with
     * 06 3B, which the OMS walker would read as a 6-byte VolFlow. It
     * must come out as a labelled hex dump instead. */
    fails += run("unknown TCH proprietary CI",
        "1644685000000000" "5262" "A2" "063B9F255900102931000000",
        (const char* const[]){ "TCH Warm water CI=A2\n", "Status  proprietary",
                               "Hex00 063B9F255900", NULL },
        "VolFlow");

    /* Techem's private heat codes (compact5 / Vario) are labelled. */
    static const uint8_t heat_codes[] = { 0x43, 0xC3 };
    for(size_t i = 0; i < sizeof(heat_codes); i++) {
        const char* label = wmbus_medium_str(heat_codes[i]);
        int bad = strcmp(label, "Heat") != 0;
        printf("%s medium 0x%02X = %s\n", bad ? "FAIL" : "ok  ", heat_codes[i], label);
        fails += bad;
    }

    printf("%s: %d failure(s)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
