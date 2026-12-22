/* BMeters Hydrodigit (Italian water meter, very widely deployed in
 * southern EU).
 *
 * The frame is OMS-conformant up to a DIF=0x0F manufacturer marker.
 * The walker handles the standard prefix (total volume, meter datetime,
 * etc.); we add the manufacturer trailer. Its first byte says which
 * sections follow, and there are two layouts.
 *
 * Versions 0x13 and 0x15 (wmbusmeters `drivers/src/hydrodigit.xmq`):
 *     bit 0 = battery voltage (1 byte, table below)
 *     bit 1 = fraud date      (BCD YY, type bits + MM, DD)
 *     bit 7 = leak date       (BCD YY MM DD)
 *     bit 2 = backflow        (4 LE bytes, litres)
 *     bit 4 = monthly history (12 x 3 LE bytes, /100 = m3)
 *
 * Versions 0x17 and 0x1E (HYDRODIGIT-S1; `hydrodigits1.xmq`, commit
 * 248777e of the wmbusmeters fork jukkapirinen/wmbusmeters):
 *     bit 0 = battery, percent (1 byte, 0 = not reported)
 *     bit 1 = backflow         (4 LE bytes, litres)
 *     bit 2 = fraud date       (BCD DD, type bits + MM, YY)
 *     bit 3 = leak date        (BCD DD MM YY)
 *     bit 4 = burst date       (BCD DD MM YY)
 *     bit 5, 6 = memory day 1, 2 (volume 4, day 1, month 1; not shown)
 *     bit 7 = monthly history  (12 x 3 LE bytes in 10 x the unit of the
 *                               total, then the day of month)
 * The upstream driver still reads 0x17 with the first layout, but its own
 * 0x17 telegrams have exactly the length of the second one.
 *
 * The 12 historic months would overflow our 16-row detail buffer, so we
 * only surface January to April as Mn1..Mn4; the full series stays
 * available via the OK→raw toggle. */

#include "../../engine/driver.h"
#include "../../../protocol/wmbus_app_layer.h"

#include <stdio.h>
#include <stdint.h>

#define ADD(...)                                                     \
    do {                                                             \
        if(pos < cap) pos += (size_t)snprintf(o + pos, cap - pos, __VA_ARGS__); \
    } while(0)

/* Index of the DIF 0x0F / 0x1F that opens the trailer, `len` if none.
 * Record by record: 0x0F and 0x1F also occur as data (minute 15, day 31),
 * so the first such byte is not the marker. `vol_vif` gets the VIF of the
 * BCD total (0x13..0x16), 0 if there is none. */
static size_t find_mfct(const uint8_t* a, size_t len, uint8_t* vol_vif) {
    /* Data bytes per DIF data field; 0x0D (LVAR) and 0x0F handled apart. */
    static const uint8_t k_len[16] = {0, 1, 2, 3, 4, 4, 6, 8, 0, 1, 2, 3, 4, 0, 6, 0};
    size_t i = 0;
    *vol_vif = 0;
    while(i < len) {
        uint8_t dif = a[i];
        if(dif == 0x2F) { i++; continue; }
        if(dif == 0x0F || dif == 0x1F) return i;
        if((dif & 0x0F) == 0x0F) break;
        uint8_t ext = a[i++] & 0x80;
        while(ext && i < len) ext = a[i++] & 0x80;
        if(i >= len) break;
        uint8_t vif = a[i++];
        if((vif & 0x7F) == 0x7C) break;      /* plain-text VIF: not used here */
        ext = vif & 0x80;
        while(ext && i < len) ext = a[i++] & 0x80;
        if(dif == 0x0C && vif >= 0x13 && vif <= 0x16) *vol_vif = vif;
        if((dif & 0x0F) == 0x0D) {
            if(i >= len || a[i] >= 0xC0) break;
            i += 1u + a[i];
        } else {
            i += k_len[dif & 0x0F];
        }
    }
    return len;
}

static uint32_t le(const uint8_t* p, size_t n) {
    uint32_t v = 0;
    while(n--) v = (v << 8) | p[n];
    return v;
}

static int bcd(uint8_t b) {
    return ((b >> 4) > 9 || (b & 0x0F) > 9) ? -1 : (b >> 4) * 10 + (b & 0x0F);
}

/* "Label  20YY-MM-DD"; nothing for an unset (00 00 00) or invalid date.
 * The top three bits of the month byte are fraud-type flags. */
static size_t add_date(char* o, size_t cap, size_t pos, const char* label,
                       uint8_t yy, uint8_t mm, uint8_t dd) {
    int y = bcd(yy), m = bcd(mm & 0x1F), d = bcd(dd);
    if(y >= 0 && m >= 1 && m <= 12 && d >= 1 && d <= 31)
        ADD("%s  20%02d-%02d-%02d\n", label, y, m, d);
    return pos;
}

static size_t add_tamper(char* o, size_t cap, size_t pos, uint8_t flags,
                         const char* a, const char* b, const char* c) {
    const char* names[3] = {a, b, c};           /* bits 7, 6, 5 */
    const char* sep = "  ";
    if(!(flags & 0xE0)) return pos;
    ADD("Tamper");
    for(int i = 0; i < 3; i++) {
        if((flags & (0x80 >> i)) && names[i]) {
            ADD("%s%s", sep, names[i]);
            sep = "+";
        }
    }
    ADD("\n");
    return pos;
}

/* wmbusmeters' fixed voltage lookup table in 1/100 V, by low nibble. */
static const uint16_t k_centivolt[16] = {370, 190, 210, 220, 230, 240, 250, 265,
                                         280, 290, 305, 320, 335, 350, 370, 370};

static size_t trailer_classic(const uint8_t* m, size_t mlen,
                              char* o, size_t cap, size_t pos) {
    uint8_t fid = m[0];
    size_t i = 1;

    if((fid & 0x01) && i < mlen) {
        unsigned cv = k_centivolt[m[i] & 0x0F];
        ADD("Volt  %u.%02u V\n", cv / 100, cv % 100);
        i++;
    }
    if((fid & 0x02) && i + 3 <= mlen) {
        pos = add_date(o, cap, pos, "Fraud", m[i], m[i + 1], m[i + 2]);
        pos = add_tamper(o, cap, pos, m[i + 1], "mag", "sensor", "removed");
        i += 3;
    }
    if((fid & 0x80) && i + 3 <= mlen) {
        pos = add_date(o, cap, pos, "Leak", m[i], m[i + 1], m[i + 2]);
        i += 3;
    }
    if((fid & 0x04) && i + 4 <= mlen) {
        unsigned long l = le(m + i, 4);
        ADD("Backflow  %lu.%03lu m3\n", l / 1000, l % 1000);
        i += 4;
    }
    if((fid & 0x10) && i + 36 <= mlen) {
        for(int month = 1; month <= 4; month++, i += 3) {
            unsigned long v = le(m + i, 3);
            if(v >= 10000000) v = 0;  /* sentinel for pre-install */
            ADD("Mn%d  %lu.%02lu m3\n", month, v / 100, v % 100);
        }
    }
    return pos;
}

static size_t trailer_s1(const uint8_t* m, size_t mlen, uint8_t vol_vif,
                         char* o, size_t cap, size_t pos) {
    /* Section sizes by contents bit. */
    static const uint8_t k_size[8] = {1, 4, 3, 3, 3, 6, 6, 37};
    uint8_t fid = m[0];
    size_t need = 1;
    for(int bit = 0; bit < 8; bit++) {
        if(fid & (1u << bit)) need += k_size[bit];
    }
    /* The sections must fill the trailer (bar 2F filler): if not, this is
     * some other layout and every value would come from the wrong bytes. */
    if(need > mlen) return pos;
    for(size_t j = need; j < mlen; j++) {
        if(m[j] != 0x2F) return pos;
    }

    size_t i = 1;
    if(fid & 0x01) {
        if(m[i] >= 1 && m[i] <= 100) ADD("Battery  %u%%\n", (unsigned)m[i]);
        i += 1;
    }
    if(fid & 0x02) {
        unsigned long l = le(m + i, 4);
        ADD("Backflow  %lu.%03lu m3\n", l / 1000, l % 1000);
        i += 4;
    }
    if(fid & 0x04) {
        pos = add_date(o, cap, pos, "Fraud", m[i + 2], m[i + 1], m[i]);
        /* 0x40 = backflow, 0x20 = overflow. */
        pos = add_tamper(o, cap, pos, m[i + 1] & 0x60, NULL, "backflow", "overflow");
        i += 3;
    }
    if(fid & 0x08) {
        pos = add_date(o, cap, pos, "Leak", m[i + 2], m[i + 1], m[i]);
        i += 3;
    }
    if(fid & 0x10) {
        pos = add_date(o, cap, pos, "Burst", m[i + 2], m[i + 1], m[i]);
        i += 3;
    }
    if(fid & 0x20) i += 6;
    if(fid & 0x40) i += 6;
    if((fid & 0x80) && vol_vif) {
        /* VIF 0x13 (total in litres) → months in units of 10 l. */
        for(int month = 1; month <= 4; month++, i += 3) {
            uint32_t v = le(m + i, 3);
            unsigned long whole = v / 100, frac = v % 100;
            for(uint8_t f = 0x13; f < vol_vif; f++) {
                whole = whole * 10 + frac / 10;
                frac = frac % 10 * 10;
            }
            if(v != 0xFFFFFF) ADD("Mn%d  %lu.%02lu m3\n", month, whole, frac);
        }
    }
    return pos;
}

static size_t decode_hydrodigit(const WmbusDecodeCtx* ctx, char* o, size_t cap) {
    if(!o || cap == 0) return 0;
    uint8_t vol_vif = 0;
    size_t cut = find_mfct(ctx->apdu, ctx->apdu_len, &vol_vif);

    size_t pos = 0;
    ADD("BMeters Hydrodigit\n");
    if(pos < cap) pos += wmbus_app_render(ctx->apdu, cut, o + pos, cap - pos);

    if(cut + 1 < ctx->apdu_len) {
        const uint8_t* m = ctx->apdu + cut + 1;
        size_t mlen = ctx->apdu_len - cut - 1;
        if(ctx->version == 0x17 || ctx->version == 0x1E)
            pos = trailer_s1(m, mlen, vol_vif, o, cap, pos);
        else
            pos = trailer_classic(m, mlen, o, cap, pos);
    }
    return pos < cap ? pos : cap - 1;
}

static const WmbusMVT k_mvt[] = {
    /* All hydrodigit telegrams identify as BMeters water (manuf BMT). */
    {"BMT", 0x13, 0x07},
    {"BMT", 0x13, 0x06},     /* warm-water variant                       */
    {"BMT", 0x13, 0x16},     /* cold-water variant seen in test telegram */
    {"BMT", 0x15, 0x07},
    {"BMT", 0x17, 0x06},
    {"BMT", 0x17, 0x07},
    {"BMT", 0x1E, 0x07},
    { {0}, 0, 0 }
};
const WmbusDriver wmbus_drv_bmeters_hydrodigit = {
    .id = "hydrodigit", .title = "BMeters Hydrodigit",
    .mvt = k_mvt, .decode_ex = decode_hydrodigit,
};
