/* Diehl Metering family — Hydrus, Sharky, Aerius gas, etc.
 *
 * All drivers in this file ride on the generic OMS DIF/VIF walker.
 * IZAR (PRIOS-scrambled payloads) has its own decoder in izar.c.
 *
 * Sources of the (M,V,T) triples below:
 *   wmbusmeters/drivers/src/{hydrus,sharky,sharky774,
 *                            aerius,dme173,dme_07}.xmq
 */

#include "../../engine/driver.h"
#include "../../../protocol/wmbus_app_layer.h"

#include <stdio.h>

/* ---- Diehl Hydrus (water) ---- */

/* HYDRUS 2.0 error word, record 04 FD 17: one flag per bit, E = current,
 * A = continuous (kept 3 days), H = historical (kept 15 months). From the
 * mask table of the Diehl "HYDRUS 2.0 Domestic, FW 1.1.1" product
 * specification, p. 37 (link and a display check of H05 = 0x00080000 in
 * wmbusmeters issue #2204). 0: bit not in the table. */
#define E(n) (n)
#define A(n) (0x40 | (n))
#define H(n) (0x80 | (n))
static const uint8_t k_hydrus_flag[] = {
    A(1),  A(4),  A(2),  A(5),  A(11), A(6),  A(17), A(22), /* bits 0..7   */
    A(14), A(13), E(11), E(7),  E(12), E(14), E(13), E(0),  /* bits 8..15  */
    E(18), E(9),  H(4),  H(5),  H(11), H(6),  H(17), 0,     /* bits 16..23 */
    H(12), H(22), H(14), H(13),                             /* bits 24..27 */
};
#undef E
#undef A
#undef H

static const char* hydrus_flag_name(uint8_t number) {
    switch(number) {
    case 0: return "comm limit";
    case 1: return "checksum";
    case 2: return "temp sensor";
    case 4: return "flow sensor";
    case 5: return "leakage";
    case 6: return "backflow";
    case 7: return "air in pipe";
    case 9: return "low battery";
    case 11: return "undersized";
    case 12: return "no usage";
    case 13: return "high temp";
    case 14: return "freeze risk";
    case 17: return "fallback";
    case 18: return "log access";
    case 22: return "interference";
    default: return "";
    }
}

/* The flags of the current 4-byte error word. */
static void hydrus_flags_cb(const WmbusRecord* r, void* ctx) {
    if(r->hdr_len == 3 && r->hdr[0] == 0x04 && r->hdr[1] == 0xFD && r->hdr[2] == 0x17 &&
       r->raw_len == 4)
        *(uint32_t*)ctx = (uint32_t)r->raw[0] | ((uint32_t)r->raw[1] << 8) |
                          ((uint32_t)r->raw[2] << 16) | ((uint32_t)r->raw[3] << 24);
}

static size_t hydrus_notes(uint8_t version, uint8_t medium, const uint8_t* rec, size_t len,
                           char* out, size_t cap) {
    out[0] = 0;
    /* HYDRUS 2.0 only: version 0x76 (the specification) and 0x61. */
    if((version != 0x76 && version != 0x61) || medium != 0x07) return 0;
    uint32_t flags = 0;
    wmbus_app_parse(rec, len, hydrus_flags_cb, &flags);

    size_t pos = 0;
    for(unsigned bit = 0; bit < sizeof(k_hydrus_flag); bit++) {
        uint8_t f = k_hydrus_flag[bit];
        if(!f || !(flags & (1UL << bit))) continue;
        int n = snprintf(out + pos, cap - pos, "%s  %c%02u %s\n",
                         (f & 0x80) ? "PastError" : "Error",
                         (f & 0x80) ? 'H' : (f & 0x40) ? 'A' : 'E', (unsigned)(f & 0x3F),
                         hydrus_flag_name(f & 0x3F));
        if(n < 0 || (size_t)n >= cap - pos) {
            out[pos] = 0; /* whole rows only */
            break;
        }
        pos += (size_t)n;
    }
    return pos;
}

static const WmbusMVT k_mvt_hydrus[] = {
    {"DME", 0x70, 0x06},
    {"DME", 0x70, 0x07},
    {"DME", 0x70, 0x16},
    {"DME", 0x76, 0x07},
    {"DME", 0x61, 0x07},
    {"DME", 0x75, 0x07},
    {"HYD", 0x24, 0x07},
    {"HYD", 0x8B, 0x06},
    {"HYD", 0x8B, 0x07},
    /* HYD,85,07 and HYD,86,07 are IZAR (PRIOS), see izar.c. */
    { {0}, 0, 0 }
};
const WmbusDriver wmbus_drv_diehl_hydrus = {
    .id = "diehl-hydrus", .title = "Diehl Hydrus water",
    .mvt = k_mvt_hydrus, .decode = NULL, .notes = hydrus_notes,
};

/* ---- Diehl Sharky (heat / cooling) ---- */
static const WmbusMVT k_mvt_sharky[] = {
    {"DME", 0x40, 0x04},
    {"DME", 0x41, 0x04},
    {"DME", 0x41, 0x0C},
    {"DME", 0x41, 0x0D},
    {"HYD", 0x20, 0x04},
    {"SAP", 0x01, 0x04},
    {"DME", 0x40, 0x0C},
    {"HYD", 0x2F, 0x04},
    {"HYD", 0x53, 0x04},
    { {0}, 0, 0 }
};
const WmbusDriver wmbus_drv_diehl_sharky = {
    .id = "diehl-sharky", .title = "Diehl Sharky heat",
    .mvt = k_mvt_sharky, .decode = NULL,
};

/* ---- Diehl Aerius gas ---- */
static const WmbusMVT k_mvt_aerius[] = {
    {"DME", 0x30, 0x03},
    { {0}, 0, 0 }
};
const WmbusDriver wmbus_drv_diehl_aerius = {
    .id = "diehl-aerius", .title = "Diehl Aerius gas",
    .mvt = k_mvt_aerius, .decode = NULL,
};

/* ---- Generic Diehl water (DME 173, dme_07) ---- */
static const WmbusMVT k_mvt_diehl_water[] = {
    {"DME", 0x63, 0x07},
    {"DME", 0x7B, 0x07},
    {"SAP", 0x00, 0x07},
    /* (SAP,0x15,0x07) is now in izar.c — that line of meters speaks
     * PRIOS, not raw OMS. */
    { {0}, 0, 0 }
};
const WmbusDriver wmbus_drv_diehl_water = {
    .id = "diehl-water", .title = "Diehl water",
    .mvt = k_mvt_diehl_water, .decode = NULL,
};

/* IZAR (Diehl/Sappel/Hydrometer water meters with PRIOS scrambling) lives
 * in its own file `izar.c` because the LFSR decoder is non-trivial — see
 * the file header comment there for the protocol port. */
