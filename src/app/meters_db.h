#pragma once
#include "wmbus_app_i.h"

/* Find or insert a meter row by (M, ID). Returns pointer to row in table.
 * Implements simple LRU eviction when full. Caller must hold app->lock. */
WmbusMeter* meters_db_upsert(WmbusApp* app, uint16_t m, uint32_t id);

/* The decrypted text kept beside a row in clear (WmbusApp::enc_texts); put
 * drops the least recently heard one when all are taken, get returns NULL
 * when there is none. Caller must hold app->lock. */
void        meters_db_enc_text_put(WmbusApp* app, uint16_t m, uint32_t id, const char* text);
const char* meters_db_enc_text_get(const WmbusApp* app, uint16_t m, uint32_t id);
void        meters_db_enc_text_free(WmbusApp* app);
