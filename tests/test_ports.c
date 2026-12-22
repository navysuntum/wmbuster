/* Host-side regression test for the eight RE'd drivers ported from
 * wmbusmeters in Apr 2026. Each test pumps a reference telegram from
 * the upstream `wmbusmeters/src/driver_*.cc` test footer through
 * our driver and asserts that the field substring we care about
 * appears in the rendered output. */

#include "../src/drivers/engine/driver.h"
#include "../src/protocol/wmbus_link.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern const WmbusDriver wmbus_drv_bmeters_hydrodigit;
extern const WmbusDriver wmbus_drv_engelmann_hydroclima;
extern const WmbusDriver wmbus_drv_bm_hydroclima_v34;
extern const WmbusDriver wmbus_drv_sontex_rfmtx1;
extern const WmbusDriver wmbus_drv_zenner0b;
extern const WmbusDriver wmbus_drv_techem_mkradio3a;
extern const WmbusDriver wmbus_drv_gwf_water;
extern const WmbusDriver wmbus_drv_bfw_radio;
extern const WmbusDriver wmbus_drv_cma10w;
extern const WmbusDriver wmbus_drv_cma12w;
extern const WmbusDriver wmbus_drv_qundis_hca;

const WmbusDriver* const wmbus_engine_registry[] = {
    &wmbus_drv_bmeters_hydrodigit,
    &wmbus_drv_engelmann_hydroclima,
    &wmbus_drv_bm_hydroclima_v34,
    &wmbus_drv_sontex_rfmtx1,
    &wmbus_drv_zenner0b,
    &wmbus_drv_techem_mkradio3a,
    &wmbus_drv_gwf_water,
    &wmbus_drv_bfw_radio,
    &wmbus_drv_cma10w,
    &wmbus_drv_cma12w,
    &wmbus_drv_qundis_hca,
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
        if(*s == ' ' || *s == '|' || *s == '_' || *s == '\n') { s++; continue; }
        int hi = hex2nyb(*s++); if(hi < 0) break;
        int lo = hex2nyb(*s++); if(lo < 0) break;
        out[n++] = (uint8_t)((hi << 4) | lo);
    }
    return n;
}

static int run(const char* name, const WmbusDriver* drv,
               const char* hex, const char* must_contain) {
    uint8_t fr[300];
    size_t  flen = hex2bin(hex, fr, sizeof(fr));
    WmbusLinkFrame link;
    if(!wmbus_link_parse(fr, flen, &link)) {
        fprintf(stderr, "%s: link parse failed\n", name);
        return 1;
    }
    WmbusDecodeCtx ctx;
    wmbus_engine_ctx_init(&ctx, &link, link.ci, link.apdu, link.apdu_len);
    char out[1024] = {0};
    size_t n = drv->decode_ex
        ? drv->decode_ex(&ctx, out, sizeof(out))
        : drv->decode(link.M, link.version, link.medium,
                      ctx.apdu, ctx.apdu_len, out, sizeof(out));
    out[n < sizeof(out) ? n : sizeof(out) - 1] = 0;

    printf("--- %s ---\n%s\n", name, out);
    if(must_contain && !strstr(out, must_contain)) {
        fprintf(stderr, "%s: missing expected substring '%s'\n",
                name, must_contain);
        return 1;
    }
    return 0;
}

/* Decode a full frame the way the app does (`wmbus_engine_ctx_init`, then
 * the registry lookup in `wmbus_engine_decode_ctx`): every `want` must be
 * in the output, `forbid` (if set) must not. */
static int run_engine(const char* name, const char* hex,
                      const char* const* want, const char* forbid) {
    uint8_t fr[300];
    size_t  flen = hex2bin(hex, fr, sizeof(fr));
    WmbusLinkFrame link;
    if(!wmbus_link_parse(fr, flen, &link)) {
        fprintf(stderr, "%s: link parse failed\n", name);
        return 1;
    }
    WmbusDecodeCtx ctx;
    wmbus_engine_ctx_init(&ctx, &link, link.ci, link.apdu, link.apdu_len);
    char out[1024] = {0};
    wmbus_engine_decode_ctx(&ctx, out, sizeof(out));
    printf("--- %s ---\n%s\n", name, out);
    int fail = 0;
    for(; *want; want++) {
        if(!strstr(out, *want)) {
            fprintf(stderr, "%s: missing expected substring '%s'\n", name, *want);
            fail = 1;
        }
    }
    if(forbid && strstr(out, forbid)) {
        fprintf(stderr, "%s: unexpected substring '%s'\n", name, forbid);
        fail = 1;
    }
    return fail;
}

int main(void) {
    int fails = 0;

    /* Zenner B.One: bytes 8..11 LE = 0x001BBF80 = 1,818,496; /256000 = 7.1035
     * (target). Bytes after that = 0x0042A600 = 4,367,360; /256000 ≈ 17.060.
     * The wmbusmeters expected value is 17.062 — within rounding. */
    fails += run("zenner0b", &wmbus_drv_zenner0b,
        "1E44496A677308500B167AD80010252F2F0F00000000"
        "80BF1B0000A6420000",
        "Total");

    /* GWF water: status row + total walker output. We assert presence of
     * the "Mode" (power_mode) row which only the driver emits. */
    fails += run("gwfwater", &wmbus_drv_gwf_water,
        "3144E61E311022200110"
        "8C04F47ABE0420452F2F"
        "037410000004133E0000004413FFFFFFFF426CFFFF0F0120012F2F2F2F2F",
        "Mode");

    /* BMeters Hydrodigit: total_m3 walker (3.866) + voltage row from mfct
     * trailer (0x2A → low nibble 0x0A → 3.05 V). */
    fails += run("hydrodigit", &wmbus_drv_bmeters_hydrodigit,
        "4E44B4098686868613077AF00040052F2F"
        "0C1366380000046D27287E2A"
        "0F150E00000000C10000D10000E60000FD00000C01002F0100410100540100680100890000A00000B30000002F2F2F2F2F2F",
        "Volt");

    /* Synthetic Hydrodigit with the fraud bit set (frame id 0x16: fraud,
     * backflow, history). FRAUD_DATE is 3 BCD bytes (wmbusmeters issue
     * #2182; driver_hydrodigit.cc reads 4): 21 03 15, then backflow
     * 2A 01 00 00 = 0.298 m3 and month 1 C1 00 00 = 1.93 m3. With a
     * 4-byte fraud date both would read from the wrong offset. */
    for(int k = 0; k < 3; k++) {
        static const char* const want[] = {"Fraud  2021-03-15\n",
                                           "Backflow  0.298 m3\n",
                                           "Mn1  1.93 m3\n"};
        fails += run("hydrodigit fraud", &wmbus_drv_bmeters_hydrodigit,
            "5044B4098686868613077AF00040052F2F0C1366380000046D27287E2A0F162103152A010000C10000D10000E60000FD00000C01002F0100410100540100680100890000A00000B30000002F2F2F2F2F2F", want[k]);
    }

    /* wmbusmeters hydrodigit.xmq telegram, version 0x15: same layout as
     * 0x13. total 99999.999 m3, 3.2 V, backflow 0.001 m3. */
    {
        static const char* const want[] = {"99999.999", "Volt  3.20 V\n",
                                           "Backflow  0.001 m3\n", NULL};
        fails += run_engine("hydrodigit 15",
            "2144B4099163742315077A400000000C1399999999046D092A30340F050B01000000",
            want, "Fraud");
    }

    /* hydrodigit.xmq telegram, version 0x13: the month byte of the fraud
     * date carries the type in its top bits (2023-03-31, module removed). */
    {
        static const char* const want[] = {"Fraud  2023-03-31\n",
                                           "Tamper  removed\n", "347.162",
                                           "Volt  3.05 V\n",
                                           "Mn1  265.32 m3\n", NULL};
        fails += run_engine("hydrodigit fraud type",
            "4E44B4097856341213077A1D0840052F2F0C1362713400046D1432533B"
            "0F171A23233100000000A46700956A00A56D006171001F7500967800687B00"
            "927E00F481007685005B63007C6500002F2F2F", want, "Leak");
    }

    /* Version 0x17 (HYDRODIGIT-S1 layout), hydrodigit.xmq telegrams. The
     * first sits behind an ELL I (8C, CC, ACC), so it is fed from the inner
     * CI 0x7A. The contents byte 0x03 is battery + backflow here (battery 0
     * = not reported); upstream reads it as battery + fraud date. */
    {
        static const char* const want[] = {"6.735", "2023-08-10",
                                           "Backflow  0.000 m3\n", NULL};
        fails += run_engine("hydrodigit 17,06",
            "2444B4090155240317067AC00000000C1335670000046D172EEA280F030000000000",
            want, "Volt");
    }
    {
        static const char* const want[] = {"0.03", "2025-06-30",
                                           "Backflow  0.000 m3\n",
                                           "Mn1  0.00 m3\n", NULL};
        fails += run_engine("hydrodigit 17,07",
            "4C44B4096120120317077AB90000000C1330000000046D132E3E360F8F"
            "0000000000000000000000000000000000000000000000000000000000000000"
            "00000000000000000000000000000000", want, "20 00");
    }

    /* Version 0x1E, synthetic frames with the S1 layout (test vectors of
     * the fork commit 248777e). All sections: */
    {
        static const char* const want[] = {
            "491.274", "Battery  100%\n", "Backflow  0.548 m3\n",
            "Fraud  2024-04-25\n", "Tamper  overflow\n",
            "Leak  2024-04-26\n", "Burst  2024-04-27\n",
            "Mn1  1.00 m3\n", "Mn4  4.00 m3\n", NULL};
        fails += run_engine("hydrodigit 1E",
            "5B44B409410032031E077AF00000200C1374124900046D1C335039"
            "0FFF6424020000252424260424270424E80300001509D00700001609"
            "640000C800002C0100900100F40100580200BC0200200300840300E80300"
            "4C0400B0040028", want, "Volt");
    }
    /* A minute of 15 puts a 0x0F byte into the datetime record; it is not
     * the trailer marker. */
    {
        static const char* const want[] = {"19:15", "Battery  100%\n",
                                           "Backflow  0.548 m3\n", NULL};
        fails += run_engine("hydrodigit minute 15",
            "2144B409410032031E077AF00000200C1374124900046D0F3350390F036424020000",
            want, NULL);
    }
    /* Sections that do not fill the trailer: no value rather than a wrong
     * one. */
    {
        static const char* const want[] = {"491.274", NULL};
        fails += run_engine("hydrodigit 1E short",
            "2044B409410032031E077AF00000200C1374124900046D1C3350390F0364240200",
            want, "Backflow");
    }

    /* Hydroclima version 0x34, hydroclimav34.xmq telegrams (frame types
     * 0x13 and 0x12) with the display readings given there. */
    {
        static const char* const want[] = {"Now  51.7 u\n", "Previous  93.8 u\n",
                                           "AvgAmb  18.66 C\n",
                                           "PrevAmb  19.42 C\n", NULL};
        fails += run_engine("hydroclimav34 type 13",
            "2D44B009000424783408780F79130000E6F8DD118368CF6A1A6DE36B376E086C"
            "2C6E2C6E596B596B596B546B5933", want, NULL);
    }
    {
        static const char* const want[] = {"Now  0.0 u\n", "Previous  13.9 u\n",
                                           "AvgAmb  21.42 C\n",
                                           "PrevAmb  21.85 C\n", NULL};
        fails += run_engine("hydroclimav34 type 12",
            "2D44B009450440673408780FDD1200009CB133567C517A49EF4ECD461C47EF4E"
            "DE3F9954EF4EEF4E904EEF46134F", want, NULL);
    }
    /* A short frame (type 0x17, synthetic) has no 0x0800 word: no values. */
    {
        static const char* const want[] = {"Data  no readings\n", NULL};
        fails += run_engine("hydroclimav34 short",
            "1444B009000424783408780F79170000E6F8DD1183", want, "Now");
    }

    /* Sontex RFM-TX1 — legacy XOR path. */
    fails += run("rfmtx1", &wmbus_drv_sontex_rfmtx1,
        "4644B4097172737405077AA5000610"
        "1115F78184AB0F1D1E200000005904103103208047004A4800E73C00193E00453F003E4000E64000E74100F442000144001545005B460000",
        "Total");

    /* Engelmann Hydroclima — RKN0 path (036E in prefix). */
    fails += run("hydroclima", &wmbus_drv_engelmann_hydroclima,
        "2e44b0099861036853087a000020002F2F"
        "036E0000000F100043106A7D2C4A078F12202CB1242A06D3062100210000",
        "AvgAmb");
    fails += run("hydroclima title", &wmbus_drv_engelmann_hydroclima,
        "2e44b0099861036853087a000020002F2F"
        "036E0000000F100043106A7D2C4A078F12202CB1242A06D3062100210000",
        "BMeters Hydroclima\n");


    /* The TPL header after CI 0x7A (AccessNo, Status, CW) is not part of
     * the record stream. Read as records, the cma12w header F9 00 00 20
     * gave a leading "Energy 0.02 Wh" row, and the cma10w access number
     * 0x4F (a variable-length DIF) turned the whole frame into a
     * "no decoder" hex dump. wmbusmeters cma12w.xmq / cma10w.xmq tests:
     * current 23.34 C, 1 h average 23.28 C, software 4.0.0; 24.04 C. */
    {
        static const char* const want[] = {"ExtTemp  23.34 C", "ExtTemp#1  23.28 C",
                                           "SWVer  4.0.0", NULL};
        fails += run_engine("cma12w Tempo",
            "2744961566666666201B7AF9000020"
            "2F2F02651E094265180902FD1B30030DFD0F05302E302E340F",
            want, "Energy");
    }
    {
        static const char* const want[] = {"ExtTemp  24.04 C", "Humidity  58.3 %RH", NULL};
        fails += run_engine("cma10w Room",
            "6044961538551061031B7A4F0000202F2F02656409426530098201654109226571"
            "011265EC09626571015265710A02FB1A470242FB1A47028201FB1A370222FB1A19"
            "0212FB1AB70362FB1A0D0252FB1AB70302FD1B60430DFD0F05332E302E340F",
            want, "no decoder");
    }
    /* BFW 240-Radio reads a fixed layout that starts at the 2F 2F after
     * the TPL header. wmbusmeters bfw240radio.xmq: current 904, previous
     * 961, history 541 961 522 226, device date 2021-02-28. */
    {
        static const char* const want[] = {"Now  904 HCA", "Prev mon  961 HCA",
                                           "Date  2021-02-28", "H1  541", "H4  226", NULL};
        fails += run_engine("bfw240radio",
            "3644D7088877700002087ADBC000002F2F9E1F03C10388152A0000000000000000"
            "0000000000000204000404000EE2020AC1321D280221",
            want, NULL);
    }

    /* Qundis Q-Caloric speaks plain OMS records (qcaloric.xmq), read by the
     * walker. Upstream MyElement1: current 127 HCA, set date 2018-12-31,
     * 145 HCA at it, device date-time 2019-02-20 11:32. */
    {
        static const char* const want[] = {"HCA  127 u", "HCA#1  145 u",
                                           "Date#1  2018-12-31", "HCA#17  79 u",
                                           "Date#17  2019-01-31",
                                           "DateTime  2019-02-20 11:32", NULL};
        fails += run_engine("qcaloric MyElement1",
            "314493441234567835087a740000200b6e2701004b6e450100426c5f2ccb086e"
            "790000c2086c7f21326cffff046d200b7422",
            want, "2127");
    }
    /* qcaloric HCA1 (whe5x): current 304, set date 2020-09-30, 366 at it,
     * device date-time 2021-01-25 22:20. */
    {
        static const char* const want[] = {"HCA  304 u", "HCA#1  366 u",
                                           "Date#1  2020-09-30",
                                           "DateTime  2021-01-25 22:20", NULL};
        fails += run_engine("qcaloric HCA1",
            "284465323251839134087a4f0000000b6e0403004b6e660300426c9e29326cffff"
            "046d1416b921dd2f",
            want, NULL);
    }
    if(fails == 0) printf("\nAll port tests passed.\n");
    else           fprintf(stderr, "\n%d test(s) failed.\n", fails);
    return fails ? 1 : 0;
}
