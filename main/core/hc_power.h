#ifndef HC_POWER_H
#define HC_POWER_H

#include "hc_types.h"

/* HC_Control owns both this bounded working state and the Control Snapshot.
 * M05.C implements protective OFF; M06 supplies real ON/OFF frame endpoints.
 * No active GPIO command or production TX grant is exposed in this stage. */
typedef struct {
    hc_shutdown_record_t shutdown;
    int64_t last_service_us;
    uint32_t reported_faults;
    bool context_enabled;
} hc_power_runtime_t;

void hc_power_init(hc_power_runtime_t *runtime, hc_control_state_t *control,
                   bool admission_revoked);
/* Returns true if the Control projection changed. No snapshot mutex, logging
 * or DMA wait. Call before ordinary commands and before any blocking wait. */
bool hc_power_service(hc_power_runtime_t *runtime, hc_control_state_t *control);

#endif
