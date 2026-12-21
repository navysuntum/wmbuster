/*
 * Custom scan list — see scan_canvas.h for the contract.
 *
 * Layout of the 128x64 monochrome screen:
 *
 *   y = 0..10   header bar:   "868.95 T1    47 meters"
 *   y = 11..51  list area:    4 rows × 10 px (3-px gap before the first)
 *   y = 53..63  footer bar:   "Top 3   Sort: Signal"
 *
 * Each row is drawn as:
 *   [4 vertical signal bars, 11 px] [pin] [head text]   [...value at right]
 * The pin column (a 3x6 mark at x = 14) exists only while some row in the
 * list is pinned; otherwise the head starts at x = 14. A meter restored
 * from meters.csv and not heard yet this session shows a clock mark in
 * place of its signal bars, so a weak meter heard again (baseline dots)
 * never looks like one that is still waiting.
 *
 * The currently selected row is rendered inverted (filled rectangle with
 * white-on-black text) so the cursor is unmistakable even when many rows
 * are visible. Up/Down scroll the cursor through the row list, OK fires
 * the tap callback with the original meter index, Back leaves the view
 * (handled by the scene manager via the standard navigation callback).
 */

#include "scan_canvas.h"
#include "../app/wmbus_app_i.h"

#include <gui/canvas.h>
#include <gui/elements.h>
#include <input/input.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define SCAN_VISIBLE_ROWS 4
#define SCAN_ROW_HEIGHT   10
#define SCAN_HEADER_H     11
#define SCAN_FOOTER_H     11
#define SCAN_LIST_TOP     (SCAN_HEADER_H + 1)
#define SCAN_LIST_BOTTOM  (64 - SCAN_FOOTER_H - 1)

typedef struct {
    ScanRow rows[WMBUS_MAX_METERS];
    size_t  row_count;
    size_t  cursor;             /* selected row in `rows[]`               */
    size_t  scroll;             /* index of the topmost visible row       */
    char    band[16];
    char    filter[14];
    char    sort[14];
    char    stats_tail[24];   /* receiver diagnostics, e.g. "Sy 42 Dec 38" */
    char    empty_text[24];   /* shown when there are no rows           */
    uint32_t total_telegrams;
} ScanModel;

struct ScanCanvas {
    View*           view;
    ScanCanvasTapCb cb;
    void*           cb_ctx;
};

/* ---------- Drawing helpers ---------- */

/* Draws a 4-bar signal indicator. Caller is responsible for the canvas
 * pen colour BEFORE and AFTER the call — we never reset it, so the rest
 * of the row continues painting in the same colour (matters for the
 * inverted/selected row). */
static void draw_signal_bars(Canvas* c, int x, int y, int8_t rssi) {
    int level = 0;
    if(rssi >= -55)      level = 4;
    else if(rssi >= -65) level = 3;
    else if(rssi >= -75) level = 2;
    else if(rssi >= -85) level = 1;
    for(int i = 0; i < 4; i++) {
        int h  = (i + 1) * 2;
        int bx = x + i * 3;
        int by = y - h;
        if(i >= level) canvas_draw_dot(c, bx, y - 1);
        else           canvas_draw_box(c, bx, by, 2, h);
    }
}

/* Clock mark for a meter restored from meters.csv and not heard this
 * session: a 7x7 dial with two hands in the bars' column, bottom at `y`,
 * in the current pen colour (so it inverts with the selected row). Its
 * saved level is stale, so the list doesn't show it; the detail screen
 * does. */
static void draw_restored_mark(Canvas* c, int x, int y) {
    int cx = x + 5, cy = y - 4;
    canvas_draw_circle(c, cx, cy, 3);
    canvas_draw_line(c, cx, cy, cx, cy - 2);
    canvas_draw_line(c, cx, cy, cx + 1, cy);
}

static void draw_header(Canvas* c, const ScanModel* m) {
    canvas_set_font(c, FontSecondary);
    /* Inverted band/mode label on the left. */
    canvas_draw_box(c, 0, 0, 128, SCAN_HEADER_H);
    canvas_set_color(c, ColorWhite);
    canvas_draw_str(c, 2, 8, m->band);
    char count[20];
    snprintf(count, sizeof(count), "%u/%lu",
             (unsigned)m->row_count, (unsigned long)m->total_telegrams);
    int w = canvas_string_width(c, count);
    canvas_draw_str(c, 128 - w - 2, 8, count);
    canvas_set_color(c, ColorBlack);
}

static void draw_footer(Canvas* c, const ScanModel* m) {
    /* Filter+sort left, optional stats trailer right-aligned. Drop sort
     * label first if the trailer would clip. */
    canvas_set_font(c, FontSecondary);
    int y0 = 64 - SCAN_FOOTER_H;
    canvas_draw_line(c, 0, y0, 127, y0);

    int tail_w = 0;
    if(m->stats_tail[0]) tail_w = canvas_string_width(c, m->stats_tail);

    char left[32];
    if(tail_w > 0 && tail_w > 60)
        snprintf(left, sizeof(left), "%s", m->filter);
    else
        snprintf(left, sizeof(left), "%s  %s", m->filter, m->sort);
    canvas_draw_str(c, 2, 64 - 2, left);

    if(m->stats_tail[0])
        canvas_draw_str(c, 128 - tail_w - 2, 64 - 2, m->stats_tail);
}

static void fit_scan_text(Canvas* c, char* s, int max_w) {
    while(canvas_string_width(c, s) > max_w && s[0]) {
        s[strlen(s) - 1] = 0;
    }
}

/* Head forms, from fullest to most compact. The list picks one form for
 * all rows (scan_head_form), so neighbouring rows never mix "Heat" and
 * "H" just because one ID or value has wider digits. */
enum { HeadFull = 0, HeadLetter, HeadCompact, HeadFormCount };

/* Build `form` of a "MFR MEDIUM TAIL" head into `out`:
 *   HeadFull "TCH Heat 5614", HeadLetter "TCH H 5614", HeadCompact "TCH 5614".
 * A head that isn't three words is copied as is. */
static void make_head(const char* head, int form, char* out, size_t cap) {
    const char* first_space = strchr(head, ' ');
    const char* last_space = strrchr(head, ' ');
    if(form == HeadFull || !first_space || first_space == last_space) {
        snprintf(out, cap, "%s", head);
        return;
    }
    int mfr_len = (int)(first_space - head);
    if(form == HeadLetter)
        snprintf(out, cap, "%.*s %c %s", mfr_len, head, first_space[1], last_space + 1);
    else
        snprintf(out, cap, "%.*s %s", mfr_len, head, last_space + 1);
}

static int right_edge_for(bool has_scrollbar) {
    return has_scrollbar ? 122 : 126;
}

#define SCAN_TEXT_X     14
#define SCAN_PIN_X      SCAN_TEXT_X
#define SCAN_TEXT_X_PIN (SCAN_TEXT_X + 5)

/* The head's x: shifted right to make room for the pin mark when any row
 * is pinned, so heads stay aligned across rows. */
static int scan_text_x(const ScanModel* m) {
    for(size_t i = 0; i < m->row_count; i++)
        if(m->rows[i].pinned) return SCAN_TEXT_X_PIN;
    return SCAN_TEXT_X;
}

/* Pin mark: a 3x3 head on a 1-px stem, bottom at `y`, in the current pen
 * colour (so it inverts with the selected row). */
static void draw_pin(Canvas* c, int x, int y) {
    canvas_draw_box(c, x, y - 6, 3, 3);
    canvas_draw_line(c, x + 1, y - 3, x + 1, y - 1);
}

/* The row's value, cut from the right so that the compact head always
 * keeps its room: the head ("MFR ID") is the only stable identifier. The
 * width is measured, not fixed, because wide digits make "TCH 5620" wider
 * than "TCH 5614". Returns the value's width. */
static int fit_row_value(Canvas* c, const ScanRow* r, int right_edge, int text_x,
                         char* val, size_t cap) {
    char compact[28];
    make_head(r->head, HeadCompact, compact, sizeof(compact));
    snprintf(val, cap, "%s", r->value);
    int max_val_w = right_edge - text_x - (int)canvas_string_width(c, compact) - 4;
    if(max_val_w < 0) max_val_w = 0;
    fit_scan_text(c, val, max_val_w);
    return val[0] ? (int)canvas_string_width(c, val) : 0;
}

/* The fullest head form that fits in every row of the list. */
static int scan_head_form(Canvas* c, const ScanModel* m, bool has_scrollbar, int text_x) {
    canvas_set_font(c, FontSecondary);
    int right_edge = right_edge_for(has_scrollbar);
    int form = HeadFull;
    for(size_t i = 0; i < m->row_count && form < HeadCompact; i++) {
        const ScanRow* r = &m->rows[i];
        char val[24];
        int max_head_w = right_edge - text_x - fit_row_value(c, r, right_edge, text_x, val, sizeof(val)) - 4;
        char head[28];
        for(;;) {
            make_head(r->head, form, head, sizeof(head));
            if(form == HeadCompact || (int)canvas_string_width(c, head) <= max_head_w) break;
            form++;
        }
    }
    return form;
}

static void draw_row(Canvas* c, int y_top, const ScanRow* r, bool selected,
                     bool has_scrollbar, int head_form, int text_x) {
    /* Selected rows paint inverted; the pen colour must remain set across
     * every draw call in the row. */
    if(selected) {
        canvas_set_color(c, ColorBlack);
        canvas_draw_box(c, 0, y_top, 128, SCAN_ROW_HEIGHT);
        canvas_set_color(c, ColorWhite);   /* paint everything else white */
    } else {
        canvas_set_color(c, ColorBlack);
    }

    if(r->restored) draw_restored_mark(c, 1, y_top + SCAN_ROW_HEIGHT - 1);
    else            draw_signal_bars(c, 1, y_top + SCAN_ROW_HEIGHT - 1, r->rssi);

    canvas_set_font(c, FontSecondary);
    int text_y = y_top + SCAN_ROW_HEIGHT - 2;
    const int right_edge = right_edge_for(has_scrollbar);

    /* The caller fills `value` with the decoded reading or a status
     * badge (ENC / BAD / DEC). */
    char val[24];
    int vw = fit_row_value(c, r, right_edge, text_x, val, sizeof(val));

    char head[28];
    make_head(r->head, head_form, head, sizeof(head));
    int max_head_w = right_edge - text_x - vw - 4;
    if(max_head_w < 0) max_head_w = 0;
    fit_scan_text(c, head, max_head_w);   /* safety net, not reached normally */

    if(r->pinned) draw_pin(c, SCAN_PIN_X, text_y);
    canvas_draw_str(c, text_x, text_y, head);
    if(val[0]) canvas_draw_str(c, right_edge - vw, text_y, val);

    canvas_set_color(c, ColorBlack);
}

/* ---------- View callbacks ---------- */

static void scan_view_draw(Canvas* c, void* m_) {
    const ScanModel* m = m_;
    canvas_clear(c);
    draw_header(c, m);

    if(m->row_count == 0) {
        canvas_set_font(c, FontPrimary);
        canvas_draw_str_aligned(c, 64, 32, AlignCenter, AlignCenter,
                                m->empty_text[0] ? m->empty_text : "Listening...");
        draw_footer(c, m);
        return;
    }

    bool has_scrollbar = m->row_count > SCAN_VISIBLE_ROWS;
    int text_x = scan_text_x(m);
    int head_form = scan_head_form(c, m, has_scrollbar, text_x);

    /* Visible window: rows[scroll .. scroll+SCAN_VISIBLE_ROWS-1]. */
    for(size_t i = 0; i < SCAN_VISIBLE_ROWS; i++) {
        size_t idx = m->scroll + i;
        if(idx >= m->row_count) break;
        int y = SCAN_LIST_TOP + (int)i * SCAN_ROW_HEIGHT;
        draw_row(c, y, &m->rows[idx], idx == m->cursor, has_scrollbar, head_form, text_x);
    }

    /* Scrollbar — thin column on the right edge of the list area. */
    if(has_scrollbar) {
        elements_scrollbar_pos(c, 127, SCAN_LIST_TOP, SCAN_LIST_BOTTOM - SCAN_LIST_TOP,
                               m->cursor, m->row_count);
    }

    draw_footer(c, m);
}

static bool scan_view_input(InputEvent* ev, void* ctx) {
    ScanCanvas* sc = ctx;
    if(ev->type != InputTypeShort && ev->type != InputTypeRepeat) return false;
    bool handled = false;
    bool need_redraw = false;

    if(ev->key == InputKeyUp || ev->key == InputKeyDown) {
        with_view_model(sc->view, ScanModel * m,
            {
                if(m->row_count == 0) {
                    /* nothing */
                } else if(ev->key == InputKeyUp) {
                    if(m->cursor > 0) m->cursor--;
                    if(m->cursor < m->scroll) m->scroll = m->cursor;
                    need_redraw = true;
                } else {
                    if(m->cursor + 1 < m->row_count) m->cursor++;
                    if(m->cursor >= m->scroll + SCAN_VISIBLE_ROWS)
                        m->scroll = m->cursor - SCAN_VISIBLE_ROWS + 1;
                    need_redraw = true;
                }
            },
            need_redraw);
        handled = true;
    } else if(ev->key == InputKeyOk && ev->type == InputTypeShort) {
        uint16_t mi = 0xFFFF;
        with_view_model(sc->view, ScanModel * m,
            {
                if(m->cursor < m->row_count) mi = m->rows[m->cursor].meter_idx;
            },
            false);
        if(mi != 0xFFFF && sc->cb) sc->cb(sc->cb_ctx, mi);
        handled = true;
    }
    return handled;
}

/* ---------- Public API ---------- */

ScanCanvas* scan_canvas_alloc(void) {
    ScanCanvas* sc = malloc(sizeof(ScanCanvas));
    memset(sc, 0, sizeof(*sc));
    sc->view = view_alloc();
    view_allocate_model(sc->view, ViewModelTypeLocking, sizeof(ScanModel));
    view_set_context(sc->view, sc);
    view_set_draw_callback(sc->view, scan_view_draw);
    view_set_input_callback(sc->view, scan_view_input);
    return sc;
}

void scan_canvas_free(ScanCanvas* sc) {
    if(!sc) return;
    view_free(sc->view);
    free(sc);
}

View* scan_canvas_get_view(ScanCanvas* sc) { return sc->view; }

void scan_canvas_set_tap_callback(ScanCanvas* sc, ScanCanvasTapCb cb, void* ctx) {
    sc->cb = cb;
    sc->cb_ctx = ctx;
}

void scan_canvas_set_rows(ScanCanvas* sc, const ScanRow* rows, size_t n) {
    if(n > WMBUS_MAX_METERS) n = WMBUS_MAX_METERS;
    with_view_model(sc->view, ScanModel * m,
        {
            memcpy(m->rows, rows, n * sizeof(ScanRow));
            m->row_count = n;
            if(m->cursor >= n) m->cursor = n ? n - 1 : 0;
            if(m->scroll > m->cursor) m->scroll = m->cursor;
            if(m->cursor >= m->scroll + SCAN_VISIBLE_ROWS)
                m->scroll = m->cursor - SCAN_VISIBLE_ROWS + 1;
        },
        true);
}

void scan_canvas_set_meta(ScanCanvas* sc, const char* band,
                          const char* filter, const char* sort,
                          uint32_t total_telegrams,
                          const char* stats_tail) {
    with_view_model(sc->view, ScanModel * m,
        {
            if(band)   { strncpy(m->band, band,     sizeof(m->band)   - 1); m->band[sizeof(m->band) - 1]     = 0; }
            if(filter) { strncpy(m->filter, filter, sizeof(m->filter) - 1); m->filter[sizeof(m->filter) - 1] = 0; }
            if(sort)   { strncpy(m->sort, sort,     sizeof(m->sort)   - 1); m->sort[sizeof(m->sort) - 1]     = 0; }
            if(stats_tail) {
                strncpy(m->stats_tail, stats_tail, sizeof(m->stats_tail) - 1);
                m->stats_tail[sizeof(m->stats_tail) - 1] = 0;
            } else {
                m->stats_tail[0] = 0;
            }
            m->total_telegrams = total_telegrams;
        },
        true);
}

void scan_canvas_set_empty_text(ScanCanvas* sc, const char* text) {
    with_view_model(sc->view, ScanModel * m,
        {
            strncpy(m->empty_text, text ? text : "", sizeof(m->empty_text) - 1);
            m->empty_text[sizeof(m->empty_text) - 1] = 0;
        },
        true);
}
