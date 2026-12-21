#pragma once
#include <stdint.h>
#include <stddef.h>
#include <storage/storage.h>
#include "../protocol/wmbus_link.h"

/* Append one telegram to this session's log file in WMBUS_APP_LOG_DIR
 * (session_YYYY-MM-DD_HH-MM-SS.log from the RTC, session_noclock_<tick>.log
 * when the clock is invalid). Writes a `RAW <tick> <rssi> <hex>` line, a
 * JSON line with the link header and device_time, and the decoded text.
 * Returns true on success. */
bool wmbus_log_telegram(
    Storage* storage,
    const uint8_t* frame, size_t len,
    int8_t rssi,
    const WmbusLinkFrame* link,
    const char* parsed_text);
