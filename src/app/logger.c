#include "logger.h"
#include "wmbus_app_i.h"
#include "../protocol/wmbus_manuf.h"
#include <furi.h>
#include <stdio.h>
#include <string.h>

static void write_str(File* f, const char* s) {
    storage_file_write(f, s, strlen(s));
}

bool wmbus_log_telegram(
    Storage* storage,
    const uint8_t* frame, size_t len,
    int8_t rssi,
    const WmbusLinkFrame* link,
    const char* parsed_text) {
    storage_simply_mkdir(storage, WMBUS_APP_DATA_DIR);
    storage_simply_mkdir(storage, WMBUS_APP_LOG_DIR);

    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    bool clock_ok = datetime_validate_datetime(&dt);

    /* One file per power-on session, named by the RTC date and time. */
    static char path[160];
    static bool init;
    if(!init) {
        if(clock_ok) {
            snprintf(path, sizeof(path),
                     "%s/session_%04u-%02u-%02u_%02u-%02u-%02u.log",
                     WMBUS_APP_LOG_DIR, dt.year, dt.month, dt.day,
                     dt.hour, dt.minute, dt.second);
            /* Same second as an earlier session: add _001, _002, ... */
            size_t base = strlen(path) - 4; /* before ".log" */
            for(unsigned k = 1; k < 1000 && storage_common_exists(storage, path); k++) {
                snprintf(path + base, sizeof(path) - base, "_%03u.log", k);
            }
        } else {
            snprintf(path, sizeof(path), "%s/session_noclock_%lu.log",
                     WMBUS_APP_LOG_DIR, (unsigned long)furi_get_tick());
        }
        init = true;
    }

    char stamp[48] = "";
    if(clock_ok) {
        snprintf(stamp, sizeof(stamp), "%04u-%02u-%02uT%02u:%02u:%02u",
                 dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
    }

    File* f = storage_file_alloc(storage);
    if(!storage_file_open(f, path, FSAM_WRITE, FSOM_OPEN_APPEND)) {
        storage_file_free(f); return false;
    }

    /* Line 1: raw hex */
    char hdr[64];
    snprintf(hdr, sizeof(hdr), "RAW %lu %d ",
             (unsigned long)furi_get_tick(), (int)rssi);
    write_str(f, hdr);
    char hx[3];
    for(size_t i = 0; i < len; i++) {
        snprintf(hx, sizeof(hx), "%02X", frame[i]);
        storage_file_write(f, hx, 2);
    }
    write_str(f, "\n");

    /* Line 2: JSON header */
    char m[4]; wmbus_manuf_decode(link->M, m);
    char json[224];
    int n = snprintf(json, sizeof(json),
        "JSON {\"manuf\":\"%s\",\"id\":\"%08lX\",\"ver\":%u,\"med\":%u,"
        "\"c\":%u,\"ci\":%u,\"enc\":%u,\"rssi\":%d,\"device_time\":\"%s\"}\n",
        m, (unsigned long)link->id, link->version, link->medium,
        link->C, link->ci, link->enc_mode, (int)rssi, stamp);
    if(n < 0) n = 0;
    if(n >= (int)sizeof(json)) n = sizeof(json) - 1; /* truncated */
    storage_file_write(f, json, (uint16_t)n);

    /* Line 3+: human readable */
    if(parsed_text && *parsed_text) {
        write_str(f, "TXT ");
        write_str(f, parsed_text);
        if(parsed_text[strlen(parsed_text) - 1] != '\n') write_str(f, "\n");
    }

    storage_file_close(f); storage_file_free(f);
    return true;
}
