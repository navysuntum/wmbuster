/* Custom canvas widget for the meter list. Stock Submenu can't render
 * signal bars or right-aligned values, so this widget owns its own
 * cursor / scroll / row data and is mutated only on the GUI thread. */

#pragma once

#include <gui/view.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct ScanCanvas ScanCanvas;

/* `meter_idx` is the index into WmbusApp::meters[] passed to the on-tap
 * callback. */
typedef struct {
    uint16_t meter_idx;
    int8_t   rssi;
    bool     encrypted;
    bool     pinned;     /* favourite: drawn with a pin mark         */
    bool     restored;   /* from meters.csv, not heard: clock mark  */
    char     head[16];   /* "MFR Medium 1234", see format_head       */
    char     value[20];  /* short reading, e.g. "Now 3 u"           */
} ScanRow;

ScanCanvas* scan_canvas_alloc(void);
void        scan_canvas_free(ScanCanvas* sc);
View*       scan_canvas_get_view(ScanCanvas* sc);

/* OK-tap callback. ctx is the user-supplied pointer set previously. */
typedef void (*ScanCanvasTapCb)(void* ctx, uint16_t meter_idx);
void scan_canvas_set_tap_callback(ScanCanvas* sc, ScanCanvasTapCb cb, void* ctx);

/* Replace the row set in place, with no second copy of it in RAM: `fill`
 * writes up to WMBUS_MAX_METERS rows straight into the widget's model,
 * under its lock, and returns how many it wrote. */
typedef size_t (*ScanCanvasFillCb)(ScanRow* rows, void* ctx);
void scan_canvas_fill_rows(ScanCanvas* sc, ScanCanvasFillCb fill, void* ctx);

/* Set header (band/mode) and footer (filter/sort) labels. `total_telegrams`
 * is shown next to the meter count so the user sees the radio is still
 * receiving even after the meter table fills. `stats_tail` is an optional
 * right-aligned diagnostics string — pass "" to hide it. */
void scan_canvas_set_meta(ScanCanvas* sc, const char* band,
                          const char* filter, const char* sort,
                          uint32_t total_telegrams,
                          const char* stats_tail);

/* Text shown centred when the list has no rows; "" or NULL shows
 * "Listening...". */
void scan_canvas_set_empty_text(ScanCanvas* sc, const char* text);
