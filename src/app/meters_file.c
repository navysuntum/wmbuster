/* meters.csv (the meter table kept across launches) and the CSV export on
 * the SD card. The line formats are in meters_store.c. */

#include "wmbus_app_i.h"
#include "meters_db.h"
#include "meters_merge.h"
#include "meters_store.h"

#include <datetime/datetime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One line at a time: the table is ~20 KB as text, too big to buffer.
 * The buffers are allocated only while a file is read or written. */
#define LINE_CAP WMBUS_METER_LINE_MAX

/* A save is written here and then takes the place of meters.csv, which
 * holds rows the table may not have (meters_merge.h). */
#define METERS_TMP_FILE WMBUS_APP_METERS_FILE ".tmp"

static size_t file_read(void* ctx, void* buf, size_t n) {
    return storage_file_read(ctx, buf, n);
}

static bool file_rewind(void* ctx) {
    return storage_file_seek(ctx, 0, true);
}

static bool file_write(void* ctx, const void* buf, size_t n) {
    return storage_file_write(ctx, buf, n) == n;
}

void wmbus_meters_load(WmbusApp* app) {
    /* The last save was cut short after it removed the old file. */
    if(!storage_file_exists(app->storage, WMBUS_APP_METERS_FILE) &&
       storage_file_exists(app->storage, METERS_TMP_FILE))
        storage_common_rename(app->storage, METERS_TMP_FILE, WMBUS_APP_METERS_FILE);

    File* file = storage_file_alloc(app->storage);
    if(!storage_file_open(file, WMBUS_APP_METERS_FILE, FSAM_READ, FSOM_OPEN_EXISTING)) {
        storage_file_free(file); /* no file yet: start with an empty list */
        return;
    }
    WmbusMetersReader* reader = malloc(sizeof(*reader));
    /* A line is parsed here first: whether it gets a row depends on the heap. */
    WmbusMeter* parsed = malloc(sizeof(*parsed));
    wmbus_meters_reader_init(reader, file_read, file);
    while(app->meters.count < WMBUS_MAX_METERS && wmbus_meters_reader_next(reader, parsed))
        meter_table_load(&app->meters, &app->favourites, meters_db_may_alloc(app), parsed);
    free(parsed);
    free(reader);
    storage_file_close(file);
    storage_file_free(file);
}

bool wmbus_meters_save(WmbusApp* app) {
    storage_simply_mkdir(app->storage, WMBUS_APP_DATA_DIR);
    File* in = storage_file_alloc(app->storage);
    File* out = storage_file_alloc(app->storage);
    const WmbusMetersOld old = {.read = file_read, .rewind = file_rewind, .ctx = in};
    bool have_old =
        storage_file_open(in, WMBUS_APP_METERS_FILE, FSAM_READ, FSOM_OPEN_EXISTING);
    /* A file that is there but can't be read is left alone. */
    bool ok = have_old || storage_file_get_error(in) == FSE_NOT_EXIST;
    ok = ok && storage_file_open(out, METERS_TMP_FILE, FSAM_WRITE, FSOM_CREATE_ALWAYS);
    if(ok) {
        ok = wmbus_meters_merge(
            have_old ? &old : NULL, &app->meters, &app->favourites, file_write, out);
        /* A read error looks like the end of the file. */
        if(have_old && storage_file_get_error(in) != FSE_OK) ok = false;
        if(!storage_file_close(out)) ok = false;
    }
    if(have_old) storage_file_close(in);
    storage_file_free(out);
    storage_file_free(in);

    if(!ok) {
        storage_common_remove(app->storage, METERS_TMP_FILE);
        return false;
    }
    if(storage_common_rename(app->storage, METERS_TMP_FILE, WMBUS_APP_METERS_FILE) == FSE_OK)
        return true;
    /* The firmware renames by copying, so meters.csv may be cut short now.
     * The next load takes the complete copy instead. */
    if(storage_file_exists(app->storage, METERS_TMP_FILE))
        storage_common_remove(app->storage, WMBUS_APP_METERS_FILE);
    return false;
}

size_t wmbus_meters_saved_only(WmbusApp* app, const MeterTable* table) {
    File* file = storage_file_alloc(app->storage);
    size_t n = 0;
    if(storage_file_open(file, WMBUS_APP_METERS_FILE, FSAM_READ, FSOM_OPEN_EXISTING)) {
        const WmbusMetersOld old = {.read = file_read, .rewind = file_rewind, .ctx = file};
        n = wmbus_meters_left_out(&old, table, &app->favourites);
        storage_file_close(file);
    }
    storage_file_free(file);
    return n;
}

bool wmbus_meters_clear(Storage* storage) {
    /* The copy first: alone, it would be taken for the list on the next load. */
    FS_Error tmp = storage_common_remove(storage, METERS_TMP_FILE);
    FS_Error e = storage_common_remove(storage, WMBUS_APP_METERS_FILE);
    return (tmp == FSE_OK || tmp == FSE_NOT_EXIST) && (e == FSE_OK || e == FSE_NOT_EXIST);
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
    WmbusMeter* row = malloc(sizeof(WmbusMeter));
    char* line = malloc(LINE_CAP);
    int written = 0;
    for(size_t i = 0; ok; i++) {
        furi_mutex_acquire(app->lock, FuriWaitForever);
        bool have = i < app->meters.count;
        if(have) *row = *app->meters.rows[i];
        furi_mutex_release(app->lock);
        if(!have) break;
        size_t n = wmbus_meter_export_row(row, line, LINE_CAP);
        if(n) {
            ok = storage_file_write(file, line, n) == n;
            if(ok) written++;
        }
    }
    free(line);
    free(row);
    storage_file_close(file);
    storage_file_free(file);
    return ok ? written : -1;
}
