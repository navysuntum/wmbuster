#include "status_rows.h"

#include <stdio.h>

size_t status_rows(const WmbusDriverAddr* drv, uint8_t status, DetailRow* rows) {
    uint8_t parts[WMBUS_TPL_STATUS_PARTS];
    size_t count = wmbus_tpl_status_parts(status, parts);
    for(size_t i = 0; i < count; i++) {
        DetailRow* r = &rows[i];
        const char* label = NULL;
        if(parts[i] & 0xE0)
            label = wmbus_engine_status(drv->manuf, drv->version, drv->medium, status, r->value,
                                        sizeof(r->value));
        snprintf(r->label, sizeof(r->label), "%s", label ? label : "Status");
        if(!label) wmbus_tpl_status_str(parts[i], r->value, sizeof(r->value));
    }
    return count;
}
