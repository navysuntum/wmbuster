#pragma once
#include "wmbus_app_i.h"

/* Whether the heap has room for another meter row, with what the radio
 * may still have to load set aside. */
bool meters_db_may_alloc(const WmbusApp* app);

/* Find or insert a meter row by (M, ID) and count the telegram. Evicts as
 * meter_table_insert does when the table is full or the heap is short.
 * NULL when the heap is short and the table is empty. Caller must hold
 * app->lock. */
WmbusMeter* meters_db_upsert(WmbusApp* app, uint16_t m, uint32_t id);

/* The decrypted text kept beside a row in clear (WmbusApp::enc_texts); put
 * drops the least recently heard one when all are taken, get returns NULL
 * when there is none. Caller must hold app->lock. */
void        meters_db_enc_text_put(WmbusApp* app, uint16_t m, uint32_t id, const char* text);
const char* meters_db_enc_text_get(const WmbusApp* app, uint16_t m, uint32_t id);
void        meters_db_enc_text_free(WmbusApp* app);
