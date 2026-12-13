#ifndef HC_RECOVERY_POLICY_H
#define HC_RECOVERY_POLICY_H

#include "hc_types.h"
#include "safety_config.h"
#include "hc_telemetry_policy.h"
#include "task_config.h"

/* Adapted from V1.0 safety_recovery(): native limits, freshness and
 * post-shutdown context. No new thresholds or cooling dwell. */
#define HC_RECOVERY_BLOCK_POWER         (UINT32_C(1) << 0)
#define HC_RECOVERY_BLOCK_BACKEND       (UINT32_C(1) << 1)
#define HC_RECOVERY_BLOCK_TRANSPORT     (UINT32_C(1) << 2)
#define HC_RECOVERY_BLOCK_TASKS         (UINT32_C(1) << 3)
#define HC_RECOVERY_BLOCK_CURRENT_DATA  (UINT32_C(1) << 4)
#define HC_RECOVERY_BLOCK_CURRENT_STALE (UINT32_C(1) << 5)
#define HC_RECOVERY_BLOCK_CURRENT_HIGH  (UINT32_C(1) << 6)
#define HC_RECOVERY_BLOCK_CURRENT_LOW   (UINT32_C(1) << 7)
#define HC_RECOVERY_BLOCK_CONTEXT       (UINT32_C(1) << 8)
#define HC_RECOVERY_BLOCK_CURRENT_POST  (UINT32_C(1) << 9)
#define HC_RECOVERY_BLOCK_TEMP_DATA     (UINT32_C(1) << 10)
#define HC_RECOVERY_BLOCK_TEMP_STALE    (UINT32_C(1) << 11)
#define HC_RECOVERY_BLOCK_TEMP_HIGH     (UINT32_C(1) << 12)
#define HC_RECOVERY_BLOCK_TEMP_POST     (UINT32_C(1) << 13)
#define HC_RECOVERY_BLOCK_ALARM         (UINT32_C(1) << 14)
#define HC_RECOVERY_BLOCK_CRITICAL      (UINT32_C(1) << 15)
#define HC_RECOVERY_BLOCK_SHUTDOWN      (UINT32_C(1) << 16)

static inline uint32_t hc_recovery_blockers(int64_t now, int64_t accepted,
    uint32_t generation, const hc_shutdown_record_t *off,
    const hc_control_state_t *control, const hc_render_snapshot_t *render,
    const hc_telemetry_snapshot_t *tel, const hc_safety_snapshot_t *safety,
    bool tasks_ready, bool tx_locked, bool critical_fault, bool alarm_clear)
{
    uint32_t blockers = 0;
    if (!control || !control->valid || !control->standby ||
        !control->measurement_context.valid ||
        control->measurement_context.power_state != HC_CONTEXT_STANDBY ||
        control->power.phase != HC_POWER_PHASE_IDLE ||
        control->power.gate != HC_POWER_OUTPUT_LOW ||
        control->power.oe != HC_POWER_OUTPUT_HIGH || control->power.faults ||
        control->control_status == HC_SUBSYSTEM_FAILED || control->power_status == HC_SUBSYSTEM_FAILED || !tx_locked)
        blockers |= HC_RECOVERY_BLOCK_POWER;
    if (!control || !control->valid ||
        (control->power.start_blockers & ~HC_POWER_BLOCK_EMERGENCY))
        blockers |= HC_RECOVERY_BLOCK_BACKEND;
    if (!render || !render->valid || render->timestamp_us < 0 ||
        now < render->timestamp_us || now - render->timestamp_us >= HC_RENDER_PROGRESS_TIMEOUT_US ||
        render->transport_status != HC_SUBSYSTEM_READY || render->tx_permission ||
        !render->buffer_count || render->free_count != render->buffer_count ||
        render->ready_count || render->outstanding_count || render->quarantine_count ||
        render->mandatory_completion.valid || render->fault_count) blockers |= HC_RECOVERY_BLOCK_TRANSPORT;
    if (!tasks_ready) blockers |= HC_RECOVERY_BLOCK_TASKS;
    if (critical_fault) blockers |= HC_RECOVERY_BLOCK_CRITICAL;
    if (HC_SAFETY_RESTART_WAIT_FOR_ALARM && !alarm_clear) blockers |= HC_RECOVERY_BLOCK_ALARM;

    bool boundary_valid = off && off->valid && off->complete && !off->faults &&
        off->generation == generation && accepted >= 0 && now >= accepted &&
        off->accepted_us == accepted && off->completed_us >= accepted &&
        now >= off->completed_us;
    if (!boundary_valid) blockers |= HC_RECOVERY_BLOCK_SHUTDOWN;
    const int64_t boundary = boundary_valid ? off->completed_us : accepted;
    if (!tel || !safety) return blockers | HC_RECOVERY_BLOCK_CURRENT_DATA |
        HC_RECOVERY_BLOCK_TEMP_DATA | HC_RECOVERY_BLOCK_CONTEXT |
        HC_RECOVERY_BLOCK_CURRENT_POST | HC_RECOVERY_BLOCK_TEMP_POST;

    const hc_current_measurement_t *c = &tel->current.latest_attempt;
    const hc_temperature_measurement_t *t = &tel->temperature.latest_attempt;
    const hc_sensor_quality_t cq = hc_current_quality(&tel->current, tel->release_us, now);
    const hc_sensor_quality_t tq = hc_temperature_quality(&tel->temperature, tel->release_us, now);
    const bool cv = cq.usable && safety->current.qualified &&
        safety->current.last_sequence == c->sequence;
    const bool tv = tq.usable && safety->temperature.qualified &&
        safety->temperature.last_sequence == t->sequence;
    if (!cv) blockers |= HC_RECOVERY_BLOCK_CURRENT_DATA;
    if (!cq.fresh) blockers |= HC_RECOVERY_BLOCK_CURRENT_STALE;
    if (cv && c->current_ua > (int64_t)HC_SAFETY_CURRENT_RECOVERY_MA * 1000)
        blockers |= HC_RECOVERY_BLOCK_CURRENT_HIGH;
    if (cv && c->current_ua < -(int64_t)HC_SAFETY_CURRENT_RECOVERY_NEGATIVE_TOLERANCE_MA * 1000)
        blockers |= HC_RECOVERY_BLOCK_CURRENT_LOW;
    if (!boundary_valid || !cv || c->started_us < boundary)
        blockers |= HC_RECOVERY_BLOCK_CURRENT_POST;
    if (!cv || !c->context_complete || c->context_changed || !c->settled ||
        !hc_context_settled(&c->start_context) || !hc_context_settled(&c->end_context) ||
        c->start_context.power_state != HC_CONTEXT_STANDBY ||
        c->end_context.power_state != HC_CONTEXT_STANDBY ||
        !hc_context_equal(&c->start_context, &c->end_context) ||
        !control || !hc_context_equal(&c->end_context, &control->measurement_context))
        blockers |= HC_RECOVERY_BLOCK_CONTEXT;
    if (!tv) blockers |= HC_RECOVERY_BLOCK_TEMP_DATA;
    if (!tq.fresh) blockers |= HC_RECOVERY_BLOCK_TEMP_STALE;
    if (tv && (int64_t)t->temperature_q4 * 10 > (int64_t)HC_SAFETY_TEMPERATURE_RECOVERY_DC * 16)
        blockers |= HC_RECOVERY_BLOCK_TEMP_HIGH;
    if (!boundary_valid || !tv || t->sampled_us < boundary)
        blockers |= HC_RECOVERY_BLOCK_TEMP_POST;
    return blockers;
}

#endif
