#ifndef HC_EMERGENCY_H
#define HC_EMERGENCY_H

#include <stdbool.h>
#include <stdint.h>

#include "hc_types.h"

typedef struct {
    bool latched;
    uint32_t generation;
    int64_t timestamp_us;
    hc_emergency_reason_t reason;
} hc_emergency_state_t;

bool hc_emergency_init(void);
/* Sole publisher: HC_Safety (task context). First cause remains latched.
 * Return true means latch stored, not that physical shutdown occurred. */
bool hc_emergency_publish(hc_emergency_reason_t reason);
bool hc_emergency_get(hc_emergency_state_t *copy);

#endif
