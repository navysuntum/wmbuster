/* BMeters Hydroclima heat cost allocator, versions 0x34 and 0x33. 0x34 is a
 * port of wmbusmeters `drivers/src/hydroclimav34.xmq`.
 *
 * Unlike the versions engelmann/hydroclima.c reads, the whole payload after
 * CI 0x78 is a manufacturer block:
 *
 *     [0]     0x0F
 *     [1]     seed (low byte of the telegram counter)
 *     [2]     frame type: 0x13 / 0x12 long, 0x17 short (monthly history)
 *     [9]     U, tU, C, tC: 16-bit LE words, obfuscated
 *     [33]    (type 0x12: [31]) a word whose plain value is always 0x0800
 *
 *     sent = ((((plain + A) ^ K[seed & 15]) + 0x02D3) ^ 0x7ADE) + D
 *
 * A comes from the address bytes; D differs per meter and follows from the
 * 0x0800 word. A short frame has no such word, so it gives no values.
 *
 * Version 0x33 sends the same words in the clear when the status at [3] is 0.
 * Not in wmbusmeters; from its issue #434 (a telegram with the display readings
 * next to it) and the fork heinzek/wmbusmeters 3f1075a. Most 0x33 telegrams
 * published so far are obfuscated (status 0x0200, no 0x0800 word): the formula
 * above does not fit them and no display readings are known, so no values.
 * One file and one driver for both: the bmeters pack is the largest one, with
 * next to no room left under PACK_HEAP (src/app/driver_packs.c). */

#include "../../engine/driver.h"

#include <stdio.h>
#include <stdint.h>

static uint16_t le16(const uint8_t* p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint16_t obfuscate(uint16_t plain, uint16_t a, uint16_t k) {
    return (uint16_t)((uint16_t)((uint16_t)(plain + a) ^ k) + 0x02D3) ^ 0x7ADE;
}

static uint16_t reveal(uint16_t sent, uint16_t a, uint16_t k, uint16_t d) {
    uint16_t x = (uint16_t)(sent - d) ^ 0x7ADE;
    return (uint16_t)((uint16_t)((uint16_t)(x - 0x02D3) ^ k) - a);
}

static size_t decode_v34(const WmbusDecodeCtx* ctx, char* o, size_t cap) {
    static const uint16_t k_key[16] = {
        2641,  2591,  28160, 5283,  39804, 56424, 5228,  65303,
        10694, 39854, 56477, 14183, 57667, 57823, 28745, 19734,
    };
    static const char k_title[] = "BMeters Hydroclima\n";
    const uint8_t* m = ctx->apdu;
    const uint8_t* id = ctx->a_raw;
    size_t len = ctx->apdu_len;

    bool plain = ctx->version == 0x33;
    size_t k_at = 0; /* offset of the 0x0800 word */
    if(id && len >= 3 && m[0] == 0x0F) {
        if((plain || m[2] == 0x13) && len >= 35) k_at = 33;
        else if(!plain && m[2] == 0x12 && len >= 33) k_at = 31;
    }
    if(plain && k_at && (le16(m + 3) != 0 || le16(m + k_at) != 0x0800)) k_at = 0;
    if(!k_at) {
        /* Short, unknown or unreadable frame: say so, show no numbers. */
        return (size_t)snprintf(o, cap, "%sData  no readings\n", k_title);
    }

    uint16_t a = (uint16_t)(((id[0] ^ id[3]) << 8) | (id[1] ^ id[2]));
    uint16_t k = k_key[m[1] & 0x0F];
    uint16_t d = (uint16_t)(le16(m + k_at) - obfuscate(0x0800, a, k));

    uint16_t w[4]; /* U, tU, C, tC */
    for(size_t i = 0; i < 4; i++) {
        w[i] = le16(m + 9 + 2 * i);
        if(!plain) w[i] = reveal(w[i], a, k, d);
    }
    uint16_t u = w[0], tu = w[1], c = w[2], tc = w[3];

    /* C / tC: this billing period, U / tU: the previous one. */
    return (size_t)snprintf(
        o, cap,
        "%sNow  %u.%u u\nPrevious  %u.%u u\nAvgAmb  %u.%02u C\nPrevAmb  %u.%02u C\n",
        k_title, c / 10u, c % 10u, u / 10u, u % 10u,
        tc / 100u, tc % 100u, tu / 100u, tu % 100u);
}

static const WmbusMVT k_mvt[] = {
    {"BMP", 0x33, 0x08},
    {"BMP", 0x34, 0x08},
    { {0}, 0, 0 }
};
const WmbusDriver wmbus_drv_bm_hydroclima_v34 = {
    .title = "BMeters Hydroclima",
    .mvt = k_mvt,
    .fn = &(const WmbusDriverFns){.decode_ex = decode_v34},
};
