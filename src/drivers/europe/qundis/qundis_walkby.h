/* Qundis walk-by block (0D FF 5F, "WalkByDataSet"). */
#pragma once

#include "../../engine/driver.h"

/* The block's meter type, header byte 8. */
#define QUNDIS_WALKBY_HCA   0xB0
#define QUNDIS_WALKBY_HEAT  0xC0
#define QUNDIS_WALKBY_WATER 0xC1

/* Write `title` and the OMS rows of `ctx`. A walk-by block of meter type
 * `type` with a known layout adds its readings and, after them, its monthly
 * logger, newest month first. Any other block adds nothing. */
size_t qundis_walkby_decode(const WmbusDecodeCtx* ctx, const char* title,
                            uint8_t type, char* out, size_t cap);
