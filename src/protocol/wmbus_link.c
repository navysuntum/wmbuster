#include "wmbus_link.h"
#include "wmbus_manuf.h"
#include "wmbus_medium.h"
#include <stdio.h>
#include <string.h>

/* CI codes that carry an encryption configuration word. We support the most
 * common short and long headers per OMS Vol.2. */
static void parse_encryption(const WmbusLinkFrame* f_in, WmbusLinkFrame* f_out) {
    f_out->enc_mode = 0;
    f_out->access_no = 0;
    if(f_in->apdu_len < 4) return;
    const uint8_t* p = f_in->apdu;

    /* Short header: AccessNo(1) Status(1) Conf(2) ... */
    /* Long header : ID(4) Ver(1) Med(1) AccessNo(1) Status(1) Conf(2) ... */
    size_t off = 0;
    switch(f_in->ci) {
    case 0x7A: /* short header, response (meter -> other) */
    case 0x5A: /* short, command */
        off = 0;
        break;
    case 0x72: /* long header */
    case 0x53:
    case 0x8B:
        off = 6;
        break;
    default:
        return;
    }
    if(f_in->apdu_len < off + 4) return;
    f_out->access_no = p[off];
    uint16_t conf = (uint16_t)(p[off + 2] | (p[off + 3] << 8));
    /* Encryption mode lives in bits 12..8 of the Configuration Word (per
     * OMS Vol.2 §7.2.5 + EN 13757-3 §6.4 — see also wmbusmeters
     * `meters_common_implementation.cc` which uses `(cw & 0x1F00) >> 8`).
     *
     * Earlier we used `(conf >> 12) & 0x07` which sliced the WRONG bits
     * and returned mode 2 (DES-CBC, deprecated) for every Techem v0x6A
     * frame in the wild. Real value is 5 (AES-CBC static IV) → those
     * frames now flow into the AES decrypt path correctly when a key
     * is on file. Verified against rtl_433-captured Techem traffic in
     * a residential building (CW = 0x2510 → mode 5).                  */
    f_out->enc_mode = (uint8_t)((conf >> 8) & 0x1F);
}

/* Manufacturers whose frames may carry a non-standard A field, from
 * wmbusmeters `diehl_manufacturers` (src/manufacturer_specificities.cc). */
#define M_DME 0x11A5u
#define M_EWT 0x16F4u
#define M_HYD 0x2324u
#define M_SAP 0x4C30u
#define M_SPL 0x4E0Cu

/* Port of wmbusmeters `detectDiehlFrameInterpretation` reduced to the
 * address transform it implies (`mustTransformDiehlAddress`). `fr` is the
 * whole frame, `len` >= 11. SAP_PRIOS_STD (SAP, CI 0xB0) is not
 * implemented upstream either and stays untransformed. */
static WmbusDiehlTransform diehl_transform(const uint8_t* fr, size_t len) {
    uint16_t m = (uint16_t)(fr[2] | (fr[3] << 8));
    if(m != M_DME && m != M_EWT && m != M_HYD && m != M_SAP && m != M_SPL)
        return WmbusDiehlNone;
    if(fr[1] != 0x44 && fr[1] != 0x46) return WmbusDiehlNone; /* SND_NR / SND_IR */
    uint8_t ci = fr[10];
    if(ci == 0x71) return WmbusDiehlSwap;               /* alarm: REAL_DATA */
    if(ci == 0x7A) {
        /* Bit 12 of the configuration word (frame[13..14]) set: REAL_DATA. */
        return (len >= 15 && (fr[14] & 0x10)) ? WmbusDiehlSwap : WmbusDiehlNone;
    }
    if(ci >= 0xA0 && ci <= 0xA7)                        /* PRIOS */
        return (m == M_SAP) ? WmbusDiehlSapPrios : WmbusDiehlSwap;
    if(ci >= 0xB1 && ci <= 0xB3) return WmbusDiehlSwap; /* PRIOS_SCR */
    return WmbusDiehlNone;
}

bool wmbus_link_parse(const uint8_t* fr, size_t len, WmbusLinkFrame* out) {
    if(len < 10) return false;
    memset(out, 0, sizeof(*out));
    out->L = fr[0];
    out->C = fr[1];
    out->M = (uint16_t)(fr[2] | (fr[3] << 8));
    out->id = (uint32_t)(fr[4] | (fr[5] << 8) | (fr[6] << 16) | (fr[7] << 24));
    out->version = fr[8];
    out->medium = fr[9];
    memcpy(out->a_raw, &fr[4], 6);

    if(len < 11) {
        out->ci = 0;
        out->apdu = NULL;
        out->apdu_len = 0;
        return true;
    }
    out->ci = fr[10];
    out->apdu = &fr[11];
    out->apdu_len = len - 11;

    out->diehl_transform = (uint8_t)diehl_transform(fr, len);
    if(out->diehl_transform == WmbusDiehlSwap) {
        out->version = fr[4];
        out->medium  = fr[5];
        out->id = (uint32_t)(fr[6] | (fr[7] << 8) | (fr[8] << 16) | (fr[9] << 24));
    } else if(out->diehl_transform == WmbusDiehlSapPrios) {
        out->version = 0x00;
        out->medium  = 0x07;
    }

    if(out->ci == 0x8C || out->ci == 0x8D) {
        out->ell_hdr_len = (out->ci == 0x8C) ? 2 : 6;
        if(out->apdu_len >= out->ell_hdr_len) {
            out->is_ell = true;
            out->ell_cc = out->apdu[0];
            out->ell_acc = out->apdu[1];
            if(out->ci == 0x8D) {
                memcpy(out->ell_sn, &out->apdu[2], 4);
                out->ell_sec = (uint8_t)(out->ell_sn[3] >> 5);
                if(out->ell_sec == 1) out->enc_mode = WMBUS_ENC_ELL_CTR;
            }
        } else {
            out->ell_hdr_len = 0;
        }
        return true;
    }

    parse_encryption(out, out);
    return true;
}

