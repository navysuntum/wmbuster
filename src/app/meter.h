#pragma once
/* One row of the meter table. No furi includes, so the meters.csv codec
 * (meters_store.c) builds in the host tests. */

#include <stdbool.h>
#include <stdint.h>

#include "meter_interval.h"
#include "rssi_hist.h"

#define WMBUS_MAX_METERS         32
/* The value of a row, as wmbus_text_summary takes it from the text. */
#define WMBUS_VALUE_LEN          32

/* A meter can send under one ID both in clear and encrypted (meter_kinds.h). */
typedef enum {
    MeterKindClear = 0,
    MeterKindEncrypted,
    MeterKind_Count,
} MeterKind;

/* The meter's latest encrypted telegram, kept whatever the row shows. */
typedef struct {
    bool    heard;           /* one was heard, now or in an earlier session */
    bool    decrypted_ok;
    bool    have_key;
    bool    has_status;
    uint8_t status;          /* TPL status byte, sent in clear */
    uint8_t mode;            /* security mode, 0 = not heard this session */
    uint8_t version;
    uint8_t medium;
    uint8_t ci;
} MeterEncrypted;

typedef struct {
    uint32_t id;            /* device id (binary or BCD as transmitted) */
    uint16_t manuf;         /* M field */
    uint8_t  version;
    uint8_t  medium;
    int8_t   rssi;
    RssiHist rssi_hist;     /* last RSSI_HIST_LEN rssi values, for the sparkline */
    uint32_t last_seen_tick;
    /* Per kind, as the two are sent seconds apart. */
    MeterGaps gaps[MeterKind_Count];      /* gaps between packets, this session only */
    uint32_t interval_s[MeterKind_Count]; /* learned transmit interval, 0 = unknown */
    uint32_t last_rtc;       /* RTC Unix time of the last packet, 0 = unknown */
    uint32_t telegram_count;
    MeterEncrypted enc;
    /* These three describe the telegram the row shows. */
    bool     encrypted;
    bool     decrypted_ok;
    bool     have_key;       /* a key for this meter is present in the store */
    bool     restored;       /* loaded from meters.csv, not heard this session */

    /* Per-meter snapshot of the most recent telegram. We keep these next
     * to the meter row (instead of a single global "last") so the Detail
     * view always shows data for the meter the user actually selected,
     * even when other meters are transmitting simultaneously. */
    uint8_t  ci;
    bool     has_status;     /* the latest telegram had a TPL status byte */
    uint8_t  status;         /* that byte; not saved to meters.csv */
    uint8_t  apdu_len;
    uint8_t  apdu[80];
    char     text[200];
    /* Type of the meter a radio module (type 0x37) sends for, from the long
     * TPL header; 0 = none. Not saved to meters.csv. */
    uint8_t  inner_medium;
} WmbusMeter;

/* The type to show for the meter. `medium` stays what the link header says:
 * it is part of what picks the driver. */
static inline uint8_t meter_shown_medium(const WmbusMeter* m) {
    return (m->medium == 0x37 && m->inner_medium) ? m->inner_medium : m->medium;
}
