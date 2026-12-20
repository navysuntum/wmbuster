/* meters.csv (the meter table kept across launches) and the CSV export on
 * the SD card. The line formats are in meters_store.c. */

#include "wmbus_app_i.h"
#include "meters_store.h"

#include <datetime/datetime.h>
#include <stdio.h>
#include <string.h>

/* One line at a time: the table is ~20 KB as text, too big to buffer. */
static char s_line[WMBUS_METER_LINE_MAX];

void wmbus_meters_load(Storage* storage, WmbusMeter* rows, size_t* count) {
    *count = 0;
    File* file = storage_file_alloc(storage);
    if(!storage_file_open(file, WMBUS_APP_METERS_FILE, FSAM_READ, FSOM_OPEN_EXISTING)) {
        storage_file_free(file); /* no file yet: start with an empty list */
        return;
    }
    size_t len = 0;
    bool eof = false, skipping = false;
    while(*count < WMBUS_MAX_METERS) {
        if(!eof && len < sizeof(s_line)) {
            size_t got = storage_file_read(file, s_line + len, sizeof(s_line) - len);
            if(got == 0) eof = true;
            len += got;
        }
        if(len == 0) break;
        char* nl = memchr(s_line, '\n', len);
        size_t line_len;
        if(nl) {
            line_len = (size_t)(nl - s_line);
        } else if(eof) {
            line_len = len;
        } else {
            /* Longer than any line we write: drop it up to its newline. */
            len = 0;
            skipping = true;
            continue;
        }
        if(!skipping && line_len > 0 && s_line[0] != '#' &&
           wmbus_meter_parse(s_line, line_len, &rows[*count])) {
            (*count)++;
        }
        skipping = false;
        size_t used = nl ? line_len + 1 : line_len;
        memmove(s_line, s_line + used, len - used);
        len -= used;
    }
    storage_file_close(file);
    storage_file_free(file);
}

bool wmbus_meters_save(Storage* storage, const WmbusMeter* rows, size_t count) {
    storage_simply_mkdir(storage, WMBUS_APP_DATA_DIR);
    File* file = storage_file_alloc(storage);
    bool ok = storage_file_open(file, WMBUS_APP_METERS_FILE, FSAM_WRITE, FSOM_CREATE_ALWAYS);
    if(ok) {
        size_t hl = strlen(WMBUS_METERS_HEADER);
        ok = storage_file_write(file, WMBUS_METERS_HEADER, hl) == hl;
        for(size_t i = 0; ok && i < count; i++) {
            size_t n = wmbus_meter_format(&rows[i], s_line, sizeof(s_line));
            if(n) ok = storage_file_write(file, s_line, n) == n;
        }
        storage_file_close(file);
    }
    storage_file_free(file);
    return ok;
}

bool wmbus_meters_clear(Storage* storage) {
    FS_Error e = storage_common_remove(storage, WMBUS_APP_METERS_FILE);
    return e == FSE_OK || e == FSE_NOT_EXIST;
}

int wmbus_meters_export(WmbusApp* app, char* name, size_t name_cap) {
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    snprintf(name, name_cap, "meters_%04u%02u%02u_%02u%02u%02u.csv", dt.year, dt.month,
             dt.day, dt.hour, dt.minute, dt.second);
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", WMBUS_APP_EXPORT_DIR, name);

    storage_simply_mkdir(app->storage, WMBUS_APP_DATA_DIR);
    storage_simply_mkdir(app->storage, WMBUS_APP_EXPORT_DIR);
    File* file = storage_file_alloc(app->storage);
    if(!storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_free(file);
        return -1;
    }
    const char* hdr = wmbus_meter_export_header();
    size_t hl = strlen(hdr);
    bool ok = storage_file_write(file, hdr, hl) == hl;

    /* Copy one row at a time under the lock and write it outside, so the
     * worker never waits on the SD card. */
    static WmbusMeter row;
    int written = 0;
    for(size_t i = 0; ok; i++) {
        furi_mutex_acquire(app->lock, FuriWaitForever);
        bool have = i < app->meter_count;
        if(have) row = app->meters[i];
        furi_mutex_release(app->lock);
        if(!have) break;
        size_t n = wmbus_meter_export_row(&row, s_line, sizeof(s_line));
        if(n) {
            ok = storage_file_write(file, s_line, n) == n;
            if(ok) written++;
        }
    }
    storage_file_close(file);
    storage_file_free(file);
    return ok ? written : -1;
}
