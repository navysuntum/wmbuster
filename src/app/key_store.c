#include "key_store.h"
#include "wmbus_app_i.h"
#include "key_line.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    uint16_t m;
    uint32_t id;
    uint8_t  key[16];
    bool     used;
} Entry;

struct KeyStore {
    Storage* storage;
    Entry    entries[KEY_STORE_MAX];
};

KeyStore* key_store_alloc(Storage* s) {
    KeyStore* ks = malloc(sizeof(KeyStore));
    memset(ks, 0, sizeof(*ks));
    ks->storage = s;
    return ks;
}

void key_store_free(KeyStore* ks) { free(ks); }

bool key_store_load(KeyStore* ks) {
    storage_simply_mkdir(ks->storage, WMBUS_APP_DATA_DIR);
    File* f = storage_file_alloc(ks->storage);
    bool ok = storage_file_open(f, WMBUS_APP_KEYS_FILE, FSAM_READ, FSOM_OPEN_EXISTING);
    if(!ok) { storage_file_free(f); return true; /* no file yet — fine */ }
    /* A later line for the same meter replaces an earlier one: that is how
     * a key entered on the device (appended) overrides the file's. */
    char line[128];
    size_t pos = 0;
    while(true) {
        uint8_t b;
        uint16_t r = storage_file_read(f, &b, 1);
        if(r == 0 || b == '\n') {
            line[pos] = 0;
            uint16_t m;
            uint32_t id;
            uint8_t k[16];
            if(key_line_parse(line, &m, &id, k)) key_store_set(ks, m, id, k);
            memset(k, 0, sizeof(k));
            pos = 0;
            if(r == 0) break;
            continue;
        }
        if(pos < sizeof(line) - 1) line[pos++] = (char)b;
    }
    memset(line, 0, sizeof(line));
    storage_file_close(f); storage_file_free(f);
    return true;
}

bool key_store_append(KeyStore* ks, uint16_t m, uint32_t id, const uint8_t key[16]) {
    char line[KEY_LINE_MAX + 1];
    /* line[0] is a '\n' written only when the file does not end in one. */
    size_t n = key_line_format(m, id, key, line + 1, sizeof(line) - 1);
    if(n == 0) return false;

    storage_simply_mkdir(ks->storage, WMBUS_APP_DATA_DIR);
    File* f = storage_file_alloc(ks->storage);
    bool ok = false;
    if(storage_file_open(f, WMBUS_APP_KEYS_FILE, FSAM_READ_WRITE, FSOM_OPEN_ALWAYS)) {
        uint64_t size = storage_file_size(f);
        bool need_nl = false;
        if(size > 0) {
            uint8_t last = '\n';
            if(storage_file_seek(f, (uint32_t)(size - 1), true) &&
               storage_file_read(f, &last, 1) == 1)
                need_nl = (last != '\n');
        }
        const char* out = need_nl ? line : line + 1;
        size_t len = need_nl ? n + 1 : n;
        line[0] = '\n';
        ok = storage_file_seek(f, (uint32_t)size, true) &&
             storage_file_write(f, out, len) == len;
        storage_file_close(f);
    }
    storage_file_free(f);
    memset(line, 0, sizeof(line));
    return ok;
}

bool key_store_lookup(KeyStore* ks, uint16_t m, uint32_t id, uint8_t out[16]) {
    for(int i = 0; i < KEY_STORE_MAX; i++)
        if(ks->entries[i].used && ks->entries[i].m == m && ks->entries[i].id == id) {
            memcpy(out, ks->entries[i].key, 16); return true;
        }
    return false;
}

bool key_store_set(KeyStore* ks, uint16_t m, uint32_t id, const uint8_t k[16]) {
    int free_slot = -1;
    for(int i = 0; i < KEY_STORE_MAX; i++) {
        if(ks->entries[i].used && ks->entries[i].m == m && ks->entries[i].id == id) {
            memcpy(ks->entries[i].key, k, 16); return true;
        }
        if(!ks->entries[i].used && free_slot < 0) free_slot = i;
    }
    if(free_slot < 0) return false;
    ks->entries[free_slot].used = true;
    ks->entries[free_slot].m = m;
    ks->entries[free_slot].id = id;
    memcpy(ks->entries[free_slot].key, k, 16);
    return true;
}

void key_store_iter(KeyStore* ks, KeyStoreIterCb cb, void* ctx) {
    for(int i = 0; i < KEY_STORE_MAX; i++)
        if(ks->entries[i].used)
            cb(ks->entries[i].m, ks->entries[i].id, ks->entries[i].key, ctx);
}
