#pragma once
/* The TPL status byte as rows of the detail screen. No furi includes, so it
 * builds in the host tests. */

#include "../drivers/engine/driver.h"
#include "detail_row.h"

/* One "Status" row per flag of the TPL status byte, from rows[0] on;
 * returns their number, at most WMBUS_TPL_STATUS_PARTS. The manufacturer
 * bits, and bit 4 without them, are named when `drivers` (NULL: no
 * pack is loaded) has one for `drv` (WmbusTelegram.drv, not the sender's
 * address) that knows them. */
size_t status_rows(const WmbusDriverApi* drivers, const WmbusDriverAddr* drv, uint8_t status, DetailRow* rows);
