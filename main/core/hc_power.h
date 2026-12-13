#ifndef HC_POWER_H
#define HC_POWER_H

#include "hc_types.h"
#include "diagnostic_config.h"

/* HC_Control owns this working state, normal/protective sequencing and
 * the Control Snapshot. No transport/animation callback runs in Control. */
typedef struct {
    hc_shutdown_record_t shutdown;
    int64_t last_service_us;
    uint32_t reported_faults;
    bool context_enabled, normal_off;
#if !HC_DIAG_ACTIVE_PROFILE
    uint64_t request_revision, activation_revision, user_start_revision;
    uint64_t transition_epoch, endpoint_revision, endpoint_power_revision;
    uint32_t transition_generation;
    int64_t transition_started_us;
#endif
} hc_power_runtime_t;

void hc_power_init(hc_power_runtime_t *runtime, hc_control_state_t *control,
                   bool admission_revoked);
/* Returns true if the Control projection changed. No snapshot mutex, logging
 * or DMA wait. Call before ordinary commands and before any blocking wait. */
bool hc_power_service(hc_power_runtime_t *runtime, hc_control_state_t *control);

#if !HC_DIAG_ACTIVE_PROFILE
/* Normal service is called only after independent protective service.
 * Metrics are a zero-wait copied snapshot, NULL if unavailable. */
bool hc_power_update_readiness(hc_power_runtime_t *runtime, hc_control_state_t *control,
    const hc_render_snapshot_t *render);
bool hc_power_recovery_ready(const hc_power_runtime_t *runtime, const hc_control_state_t *control,
    const hc_render_snapshot_t *render);
hc_command_result_t hc_power_request_on(hc_power_runtime_t *runtime, hc_control_state_t *control,
    const hc_render_snapshot_t *render, uint32_t generation, uint64_t epoch);
hc_command_result_t hc_power_request_off(hc_power_runtime_t *runtime, hc_control_state_t *control,
    uint32_t generation, uint64_t epoch);
bool hc_power_normal_service(hc_power_runtime_t *runtime, hc_control_state_t *control,
    const hc_render_snapshot_t *render);
/* Publish candidate settings while ACTIVE; caller commits settings only on
 * true. A failed publication does not claim successful command execution. */
bool hc_power_publish_user(hc_power_runtime_t *runtime, const hc_control_state_t *candidate,
    bool restart, uint32_t generation, uint64_t epoch);
void hc_power_fail(hc_power_runtime_t *runtime, hc_control_state_t *control, uint32_t flags);
#endif

#endif
