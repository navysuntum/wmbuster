#include "telegram.h"

#include "../drivers/engine/driver.h"
#include "../protocol/wmbus_app_layer.h"
#include "../protocol/wmbus_ell.h"
#include "../protocol/wmbus_tpl_crypto.h"

#include <stdio.h>
#include <string.h>

/* An L byte of 255 and the bytes the slicer may add; see WMBUS_MAX_FRAME. */
#define BUF_LEN 290

/* Two layers at most are opened one after the other (ELL, TPL, compact
 * expansion reads one buffer and writes the other). */
static uint8_t s_a[BUF_LEN], s_b[BUF_LEN];

static bool in_buf(const uint8_t* p, const uint8_t* buf) {
    return p >= buf && p < buf + BUF_LEN;
}

static void locked_text(const WmbusLinkFrame* link, bool key_found, char* text, size_t cap) {
    char mode[12];
    if(link->enc_mode == WMBUS_ENC_ELL_CTR)
        snprintf(mode, sizeof(mode), "ELL CTR");
    else
        snprintf(mode, sizeof(mode), "mode %u", link->enc_mode);
    if(link->enc_mode != WMBUS_ENC_ELL_CTR && link->enc_mode != 5 && link->enc_mode != 7) {
        snprintf(text, cap, "Locked (%s)\nMode not supported\n", mode);
        return;
    }
    snprintf(text, cap, "Locked (%s)\n%s", mode,
             key_found ? "Key found, decrypt failed\nWrong key? OK: edit\n" :
                         "No key on file\nOK: enter key\n");
}

void wmbus_telegram_decode(WmbusLinkFrame* link, WmbusKeyLookup lookup, void* lookup_ctx,
                           WmbusCompactCache* compact, char* text, size_t cap,
                           WmbusTelegram* out) {
    memset(out, 0, sizeof(*out));
    if(cap == 0) return;
    text[0] = 0;

    uint8_t key[16];
    bool was_ell = link->is_ell, ell_ok = !was_ell;

    /* Extended Link Layer (CI 0x8C / 0x8D, e.g. Kamstrup MULTICAL 21):
     * strip the header, decrypt AES-CTR when the SN says so, check the
     * payload CRC. What is inside is a TPL of its own, which may be
     * encrypted too (e.g. Ebeco 500: CI 0x8C, then mode 5). */
    if(was_ell) {
        bool ctr = link->enc_mode == WMBUS_ENC_ELL_CTR;
        out->encrypted = ctr;
        if(ctr && lookup) out->key_found = lookup(lookup_ctx, link->M, link->id, key);
        const uint8_t* inner = NULL;
        size_t inner_len = 0;
        if((!ctr || out->key_found) &&
           wmbus_ell_unwrap(link, out->key_found ? key : NULL, s_a, sizeof(s_a), &inner,
                            &inner_len)) {
            ell_ok = true;
            out->dec_ok = ctr;
            wmbus_link_enter_ell(link, inner, inner_len);
        }
    }

    const uint8_t* plain = link->apdu;
    size_t plain_len = link->apdu_len;

    /* OMS security modes 5 (AES-CBC, static IV) and 7 (AES-CBC, CMAC-
     * derived key): decrypt and verify the 2F 2F filler. Any other mode
     * stays locked. */
    bool tpl_dec = false;
    size_t enc_end = 0; /* end of the decrypted part of `plain` */
    if(ell_ok && link->enc_mode != 0 && link->enc_mode != WMBUS_ENC_ELL_CTR) {
        out->encrypted = true;
        if(!out->key_found && lookup && (link->enc_mode == 5 || link->enc_mode == 7))
            out->key_found = lookup(lookup_ctx, link->M, link->id, key);
        if(out->key_found)
            tpl_dec = wmbus_tpl_decrypt(link, key, s_b, sizeof(s_b), &plain, &plain_len, &enc_end);
        if(!tpl_dec) {
            plain = link->apdu;
            plain_len = link->apdu_len;
        }
        out->dec_ok = tpl_dec;
    }
    memset(key, 0, sizeof(key));

    out->ci = link->ci;
    out->data = plain;
    out->len = plain_len;

    if(out->encrypted && !out->dec_ok) {
        /* Honest status line: never values from a locked telegram. */
        locked_text(link, out->key_found, text, cap);
        return;
    }
    if(!ell_ok) {
        snprintf(text, cap, "Bad ELL frame\nCRC  mismatch\n");
        return;
    }
    if(!plain || !plain_len) return;

    /* The records: after the TPL decrypt they start at `plain`; in clear
     * the TPL header of the CI comes first. */
    uint8_t ci = link->ci;
    size_t hdr = tpl_dec ? 0 : wmbus_tpl_header_len(ci, plain, plain_len);
    const uint8_t* rec = plain + hdr;
    size_t rec_len = plain_len - hdr;
    /* The raw view shows the records as received: compact data stays so. */
    out->data = rec;
    out->len = rec_len;

    /* Compact frames: rebuild the full record stream from a built-in or
     * learned format, checked by its data CRC; full frames teach the cache
     * their format. */
    bool expanded = false;
    if(wmbus_ci_is_compact(ci)) {
        uint16_t cm = link->M;
        uint8_t cmed = link->medium;
        /* CI 0x73: the long TPL header names the meter (wmbusmeters
         * parse_TPL_73 looks the format up by its M and type). */
        if(ci == 0x73 && link->tpl_long) {
            cm = (uint16_t)(link->apdu[4] | (link->apdu[5] << 8));
            cmed = link->apdu[7];
        }
        uint8_t* full = in_buf(rec, s_b) ? s_a : s_b;
        size_t full_len = 0;
        uint16_t sig = 0;
        WmbusCompactResult r = wmbus_compact_expand(
            compact, cm, cmed, rec, rec_len, tpl_dec ? enc_end : 0, full, BUF_LEN, &full_len, &sig);
        if(r != WmbusCompactOk) {
            wmbus_compact_render_fail(r, link->M, link->medium, sig, text, cap);
            return;
        }
        rec = full;
        rec_len = full_len;
        expanded = true;
    } else if(ci == 0x78 || ci == 0x7A || ci == 0x72) {
        wmbus_compact_learn(compact, link->M, link->medium, rec, rec_len);
    }

    if(tpl_dec) {
        /* A decrypted payload is OMS-standard by definition; manufacturer
         * drivers only apply to telegrams without TPL encryption. */
        size_t pos = (size_t)snprintf(text, cap, "Decrypted OK\n");
        if(pos < cap) wmbus_app_render(rec, rec_len, text + pos, cap - pos);
        return;
    }
    /* The full link context: drivers like Diehl PRIOS need the meter ID and
     * CI byte for their keystream, and the engine keeps proprietary
     * payloads no driver claims away from the walker (a hex dump). */
    WmbusDecodeCtx ctx;
    if(expanded) {
        /* The rebuilt records go to the driver as the full CI, with the
         * TPL header of the compact frame. */
        wmbus_engine_ctx_init(&ctx, link, 0x78, rec, rec_len);
        ctx.ci = wmbus_ci_full_of(ci);
        ctx.tpl = hdr ? plain : NULL;
        ctx.tpl_len = hdr;
    } else {
        wmbus_engine_ctx_init(&ctx, link, ci, plain, plain_len);
    }
    wmbus_engine_decode_ctx(&ctx, text, cap);
}
