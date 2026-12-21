#include "wmbus_slicer.h"

#include "../protocol/wmbus_3of6.h"
#include "../protocol/wmbus_crc.h"
#include "../protocol/wmbus_manchester.h"

#include <string.h>

/* The shortest L that gives the app a full link header (10 bytes without
 * CRCs). L of Format B counts its CRC. */
#define MIN_L_FORMAT_A 9
#define MIN_L_FORMAT_B 11

/* First Format A block: 10 data bytes and their CRC. */
#define BLOCK1_LEN 12

void wmbus_slicer_reset(WmbusSlicer* s) {
    s->route = WmbusRouteNone;
    s->chip_len = 0;
    s->skip = 0;
    s->needed = 0;
    s->block1_ok = false;
}

void wmbus_slicer_init(WmbusSlicer* s, WmbusMode mode) {
    memset(s, 0, sizeof(*s));
    s->mode = mode;
}

bool wmbus_slicer_busy(const WmbusSlicer* s) {
    return s->chip_len > 0;
}

static WmbusSliceResult pick_route(WmbusSlicer* s) {
    if(s->mode == WmbusModeS1) { s->route = WmbusRouteManchester; return WmbusSliceMore; }
    if(s->mode == WmbusModeT1) { s->route = WmbusRoute3of6; return WmbusSliceMore; }

    size_t at = (s->chip_buf[0] == 0x54) ? 1 : 0;
    if(s->chip_len <= at) return WmbusSliceMore; /* the format byte is next */
    uint8_t fmt = s->chip_buf[at];
    if(fmt == 0xCD || fmt == 0x3D) {
        s->route = (fmt == 0xCD) ? WmbusRouteNrzA : WmbusRouteNrzB;
        s->skip = at + 1;
    } else if(s->mode == WmbusModeC1 || at) {
        return WmbusSliceReject;
    } else {
        s->route = WmbusRoute3of6;
    }
    return WmbusSliceMore;
}

static WmbusSliceResult slice_format_a(WmbusSlicer* s, const uint8_t* f, size_t n) {
    if(n < 1) return WmbusSliceMore;
    if(!s->needed) {
        size_t L = f[0];
        if(L < MIN_L_FORMAT_A) return WmbusSliceReject;
        /* L counts no CRCs: 2 bytes for block 1, 2 per following block of
         * up to 16 bytes. */
        s->needed = L + 1 + 2 + ((L - 9 + 15) / 16) * 2;
    }
    /* A bad first block fails the whole frame, so noise is given up after
     * 12 bytes instead of the length its random L byte claims. */
    if(!s->block1_ok && n >= BLOCK1_LEN) {
        if(wmbus_crc(f, 10) != (uint16_t)((f[10] << 8) | f[11])) return WmbusSliceReject;
        s->block1_ok = true;
    }
    if(n < s->needed) return WmbusSliceMore;
    return wmbus_crc_verify_format_a(
               f, s->needed, s->payload, sizeof(s->payload), &s->payload_len) ?
               WmbusSliceFrame :
               WmbusSliceReject;
}

static WmbusSliceResult slice_format_b(WmbusSlicer* s, const uint8_t* f, size_t n) {
    if(n < 1) return WmbusSliceMore;
    if(!s->needed) {
        if(f[0] < MIN_L_FORMAT_B) return WmbusSliceReject;
        s->needed = (size_t)f[0] + 1; /* L counts the CRCs */
    }
    if(n < s->needed) return WmbusSliceMore;
    return wmbus_crc_strip_format_b(
               f, s->needed, s->payload, sizeof(s->payload), &s->payload_len) ?
               WmbusSliceFrame :
               WmbusSliceReject;
}

static WmbusSliceResult run(WmbusSlicer* s) {
    if(s->route == WmbusRouteNone) {
        WmbusSliceResult r = pick_route(s);
        if(r != WmbusSliceMore || s->route == WmbusRouteNone) return r;
    }
    size_t n;
    switch(s->route) {
    case WmbusRouteNrzA:
        return slice_format_a(s, s->chip_buf + s->skip, s->chip_len - s->skip);
    case WmbusRouteNrzB:
        return slice_format_b(s, s->chip_buf + s->skip, s->chip_len - s->skip);
    case WmbusRouteManchester:
        n = wmbus_manchester_decode(s->chip_buf, s->chip_len * 8, WmbusManchesterIeee802,
                                    s->data_buf, sizeof(s->data_buf) * 8, NULL) / 8;
        return slice_format_a(s, s->data_buf, n);
    default:
        n = wmbus_3of6_decode(s->chip_buf, s->chip_len * 8,
                              s->data_buf, sizeof(s->data_buf), NULL);
        return slice_format_a(s, s->data_buf, n);
    }
}

WmbusSliceResult wmbus_slicer_push(WmbusSlicer* s, const uint8_t* bytes, size_t n) {
    if(n == 0) return WmbusSliceMore;
    WmbusSliceResult r = WmbusSliceReject;
    if(n <= sizeof(s->chip_buf) - s->chip_len) {
        memcpy(&s->chip_buf[s->chip_len], bytes, n);
        s->chip_len += n;
        r = run(s);
    }
    if(r != WmbusSliceMore) wmbus_slicer_reset(s);
    return r;
}
