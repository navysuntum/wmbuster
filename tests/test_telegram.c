/* Host tests for src/app/telegram.c and text_rows.c: the whole path from a
 * link frame to the text of a meter row, with the real registry. Telegrams
 * and keys are the public ones of wmbusmeters' drivers/src/<driver>.xmq. */

#include "../src/app/telegram.h"
#include "../src/app/text_rows.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void check(const char* name, bool ok, const char* text) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if(!ok) {
        failures++;
        if(text) printf("%s\n", text);
    }
}

static size_t hex2bin(const char* h, uint8_t* out, size_t cap) {
    size_t n = 0;
    for(; h[0] && h[1] && n < cap; h += 2) {
        char b[3] = {h[0], h[1], 0};
        out[n++] = (uint8_t)strtoul(b, NULL, 16);
    }
    return n;
}

/* `ctx` is the key in hex. */
static bool lookup(void* ctx, uint16_t m, uint32_t id, uint8_t key[16]) {
    (void)m;
    (void)id;
    return hex2bin(ctx, key, 16) == 16;
}

static char text[512];
static WmbusLinkFrame lf;
static WmbusCompactCache compact;

static WmbusTelegram decode(const char* hex, char* key) {
    uint8_t fr[290];
    WmbusTelegram tg;
    memset(&tg, 0, sizeof(tg));
    text[0] = 0;
    size_t n = hex2bin(hex, fr, sizeof(fr));
    if(wmbus_link_parse(fr, n, &lf))
        wmbus_telegram_decode(&lf, key ? lookup : NULL, key, &compact, text, sizeof(text), &tg);
    return tg;
}

#define EBECO    "31444514E301000001028C20807A2E002025E25DEA4F2BC8EC94920260443A95C2BF3856E3E380E889CC8233CA5D9771F289"
#define XEENY    "4344A5601900000002378C2080900F002C25265B0000F1D5D79FDD106B1B7A8020200710671E3B8F9E1767A5D00A8105A70B6E713488867AE3963AA200536119DEBF3C7B"
#define KAMWATER "4544372C060382533C168C20307A3010FF2A1001DC2E0D00CF1A85672E138D6C0AF61338403FDEB528AB264E2C61E41B06073550AA296AE9815C8A7A9868EC6C624CFBBCECB3"
#define QUALCO   "76440907086401030B0D7A78000000046D030FB726346D0000010134FD170000000004200F13CF0104240F13CF0104863B0000000004863CDC0000000413B5150600042B86F1FFFF043B030200000259C002025D2C05026194FD0C780864010384086D3B17BF258408863B000000008408863C0B000000"
#define QHEAT    "9644A732845483700A047AE70000200274FC00046D230BD3250C0605920000446D3B17BF2C4C068251000084016D3B17DE248C010605900000CC0106988500008C020629770000CC0206226600008C030682510000CC0306933600008C040602260000CC0406691800008C050633140000CC0506900900008C060618020000CC0606000000008C0706000000003C22000000000F001000"
static char k_ebeco[] = "FCC9B808216D9D1F5FF6E1A3CF7D3084";
static char k_xeeny[] = "33112233445566778899AABBCCDDEEEE";
static char k_bad[] = "000102030405060708090A0B0C0D0E0F";

static bool locked(const char* mode) {
    char head[32];
    snprintf(head, sizeof(head), "Locked (%s)\n", mode);
    return !strncmp(text, head, strlen(head));
}

/* A TPL with its own encryption inside an ELL. */
static void test_ell(void) {
    /* CI 8C, then mode 5. */
    WmbusTelegram tg = decode(EBECO, k_ebeco);
    check("ELL + mode 5 decrypts",
          tg.encrypted && tg.key_found && tg.dec_ok && strstr(text, "Energy  68600 Wh\n") &&
              strstr(text, "ExtTemp  22.8 C\n"), text);
    check("ELL + mode 5: status byte and inner CI",
          lf.has_tpl_status && lf.enc_mode == 5 && tg.ci == 0x7A, NULL);
    tg = decode(EBECO, NULL);
    check("ELL + mode 5 without a key is locked",
          tg.encrypted && !tg.key_found && !tg.dec_ok && locked("mode 5"), text);
    tg = decode(EBECO, k_bad);
    check("ELL + mode 5 with a wrong key is locked",
          tg.encrypted && tg.key_found && !tg.dec_ok && locked("mode 5"), text);

    /* CI 8C, AFL, then mode 7. */
    tg = decode(XEENY, k_xeeny);
    check("ELL + AFL + mode 7 decrypts",
          tg.dec_ok && lf.has_afl && lf.enc_mode == 7 && strstr(text, "ExtTemp  20 C\n"), text);

    /* CI 8C, then a mode we can't decrypt. Read as records it gave values
     * such as 4627470564580953363 W. */
    tg = decode(KAMWATER, k_bad);
    check("ELL + mode 10 is locked",
          tg.encrypted && !tg.dec_ok && locked("mode 10") && !strstr(text, "key"), text);
}

static void test_rows(void) {
    decode(QUALCO, NULL);
    check("cooling energy is not crowded out", strstr(text, "EnergyRev  220"), text);

    decode(QHEAT, NULL);
    char row[200], v[32];
    wmbus_text_copy(row, sizeof(row), text);
    size_t n = strlen(row);
    check("long text is cut at the end of a row",
          strlen(text) > sizeof(row) && n > 150 && row[n - 1] == '\n' && !strncmp(row, text, n),
          row);
    wmbus_text_summary(row, v, sizeof(v));
    check("summary is the current reading", !strcmp(v, "9205000 Wh"), v);

    char small[11];
    wmbus_text_copy(small, sizeof(small), "Title\nA  12345\n");
    check("a row that does not fit is dropped", !strcmp(small, "Title\n"), small);
    wmbus_text_copy(small, sizeof(small), "Title\nA  \n");
    check("a text that fits exactly is kept", !strcmp(small, "Title\nA  \n"), small);

    wmbus_text_summary("T\nErrFlags  40\nErrFlags#1  02\nVolume  7 m^3\n", v, sizeof(v));
    check("summary passes over flags", !strcmp(v, "7 m^3"), v);
    wmbus_text_summary("T\nErrFlags  40\nModel  11\n", v, sizeof(v));
    check("summary is empty when there is no reading", v[0] == 0, v);
    wmbus_text_summary("T\nSinceRead*  11931 tick\nDateTime  2021-12-01 00:24\n", v, sizeof(v));
    check("summary passes over durations", !strcmp(v, "2021-12-01 00:24"), v);
    wmbus_text_summary("T\nNow      3 u\n", v, sizeof(v));
    check("summary of a driver row", !strcmp(v, "3 u"), v);
}

int main(void) {
    test_ell();
    test_rows();
    if(failures) printf("%d failure(s)\n", failures);
    else printf("all telegram tests passed\n");
    return failures ? 1 : 0;
}
