#pragma once
/* meters.csv codec (the meter table kept across launches) and the rows of
 * the CSV export. No furi includes, so it builds in the host tests. The
 * SD file I/O lives in meters_file.c.
 *
 * meters.csv: a `# wM-Buster meters v1` header, then one meter per line:
 *
 *     MFR,IDHEX,ver,med,rssi,count,ci,flags,apduhex,last_value,text
 *
 * ver, med, ci and flags are hex bytes, rssi and count decimal. flags:
 * bit 0 encrypted, bit 1 decrypted_ok, bit 2 have_key. In last_value and
 * text, `\` is written `\\`, a newline `\n` and a comma `\,`. Lines that
 * do not parse are skipped. */

#include <stdbool.h>
#include <stddef.h>

#include "meter.h"

#define WMBUS_METERS_HEADER   "# wM-Buster meters v1\n"
/* Longest meters.csv line, newline and NUL included: every text byte
 * escaped plus the fixed fields. */
#define WMBUS_METER_LINE_MAX  768

/* Write one meters.csv line (with '\n', NUL-terminated). Returns the
 * length, or 0 if buf is too small. */
size_t wmbus_meter_format(const WmbusMeter* m, char* buf, size_t n);

/* Parse one meters.csv line (no '\n') into *out. Returns false, leaving
 * *out unspecified, if the line is malformed. A parsed row is marked
 * `restored`, with last_seen_tick 0 and an empty RSSI history. */
bool wmbus_meter_parse(const char* line, size_t len, WmbusMeter* out);

/* The CSV export: header line, then one row per meter (with '\n'). */
const char* wmbus_meter_export_header(void);
size_t wmbus_meter_export_row(const WmbusMeter* m, char* buf, size_t n);
