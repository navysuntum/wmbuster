#pragma once
/* One row of the meter table. No furi includes, so the meters.csv codec
 * (meters_store.c) builds in the host tests. */

#include <stdbool.h>
#include <stdint.h>

#include "meter_interval.h"
#include "rssi_hist.h"

#define WMBUS_MAX_METERS         32

typedef struct {
    uint32_t id;            /* device id (binary or BCD as transmitted) */
    uint16_t manuf;         /* M field */
    uint8_t  version;
    uint8_t  medium;
    int8_t   rssi;
    RssiHist rssi_hist;     /* last RSSI_HIST_LEN rssi values, for the sparkline */
    uint32_t last_seen_tick;
    MeterGaps gaps;          /* gaps between packets, this session only */
    uint32_t interval_s;     /* learned transmit interval, 0 = unknown */
    uint32_t last_rtc;       /* RTC Unix time of the last packet, 0 = unknown */
    uint32_t telegram_count;
    char     last_value[32];/* short single-line summary for the meter list */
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
} WmbusMeter;
