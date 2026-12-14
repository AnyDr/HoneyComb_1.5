#ifndef HC_CONTROL_POLICY_H
#define HC_CONTROL_POLICY_H

#include "hc_types.h"
#include "control_config.h"

/* Ingress validates syntax; descriptor-dependent validity is checked by the
 * real registry at execution in M06. Authentication belongs to the source. */
static inline bool hc_command_valid(const hc_command_t *c)
{
    if (!c || (unsigned)c->source >= HC_COMMAND_SOURCE_UNKNOWN ||
        (unsigned)c->origin > HC_COMMAND_ORIGIN_AUTOMATION)
        return false;
    if (c->source == HC_COMMAND_SOURCE_ESPNOW && (!c->device_id || !c->session_id))
        return false;
    if (c->recovery_incident_revision || c->recovery_permit_deadline_us) {
        if (!c->recovery_incident_revision || c->recovery_incident_revision==UINT64_MAX ||
            !c->recovery_permit_deadline_us || c->source!=HC_COMMAND_SOURCE_ESPNOW ||
            c->origin!=HC_COMMAND_ORIGIN_MANUAL || c->operation!=HC_COMMAND_OP_POWER_ON)
            return false;
    }
    switch (c->operation) {
    case HC_COMMAND_OP_POWER_TOGGLE:
        return c->source == HC_COMMAND_SOURCE_EC11;
    case HC_COMMAND_OP_POWER_ON:
    case HC_COMMAND_OP_POWER_OFF:
    case HC_COMMAND_OP_ADJUST_BRIGHTNESS:
    case HC_COMMAND_OP_STEP_BRIGHTNESS:
    case HC_COMMAND_OP_NEXT_ANIMATION:
    case HC_COMMAND_OP_PREVIOUS_ANIMATION:
    case HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER:
        return true;
    case HC_COMMAND_OP_OTA_START:
        return c->source == HC_COMMAND_SOURCE_ESPNOW;
    case HC_COMMAND_OP_SET_BRIGHTNESS:
        return c->args.raw >= 0 && c->args.raw <= UINT8_MAX;
    case HC_COMMAND_OP_SELECT_ANIMATION:
        return c->args.animation_id != 0;
    case HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER:
    case HC_COMMAND_OP_SET_ANIMATION_PARAMETER:
        return c->args.parameter.animation_id != 0 && c->args.parameter.parameter_id != 0;
    case HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT:
        return c->args.limit == HC_COMMAND_LIMIT_MIN || c->args.limit == HC_COMMAND_LIMIT_MAX;
    default:
        return false;
    }
}

/* Local explicit manual sources retain their existing Recovery semantics.
 * Ordinary network interactive intent is NOT a manual recovery grant.
 * Only Communication can supply network qualification. */
static inline bool hc_command_manual_recovery(const hc_command_t *c)
{
    return hc_command_valid(c) && c->origin == HC_COMMAND_ORIGIN_MANUAL &&
        (((c->source == HC_COMMAND_SOURCE_EC11 || c->source == HC_COMMAND_SOURCE_VC02) &&
          (c->operation == HC_COMMAND_OP_POWER_ON || c->operation == HC_COMMAND_OP_POWER_TOGGLE)) ||
         (c->source == HC_COMMAND_SOURCE_ESPNOW && c->recovery_incident_revision &&
          c->operation == HC_COMMAND_OP_POWER_ON));
}

static inline uint8_t hc_brightness_adjust(uint8_t raw, int32_t delta)
{
    const int64_t value = (int64_t)raw + delta;
    return value < 0 ? 0 : value > UINT8_MAX ? UINT8_MAX : (uint8_t)value;
}

static inline uint8_t hc_brightness_grid(unsigned n)
{
    return (uint8_t)((255U * n + HC_BRIGHTNESS_GRID_STEPS / 2U) /
                     HC_BRIGHTNESS_GRID_STEPS);
}

/* Find the nearest strictly greater/lesser grid point, then jump on grid.
 * Bounded by 35 positions, even at INT32_MIN/MAX. Zero steps is a no-op. */
static inline uint8_t hc_brightness_step(uint8_t raw, int32_t steps)
{
    if (!steps) return raw;
    int64_t n;
    if (steps > 0) {
        for (n = 0; n < HC_BRIGHTNESS_GRID_STEPS && hc_brightness_grid((unsigned)n) <= raw; ++n) {}
        n += (int64_t)steps - 1;
    } else {
        for (n = HC_BRIGHTNESS_GRID_STEPS; n > 0 && hc_brightness_grid((unsigned)n) >= raw; --n) {}
        n += (int64_t)steps + 1;
    }
    if (n < 0) n = 0;
    if (n > HC_BRIGHTNESS_GRID_STEPS) n = HC_BRIGHTNESS_GRID_STEPS;
    return hc_brightness_grid((unsigned)n);
}

/* ACCEPTED here means dispatch to the owner backend, not a second receipt
 * ACK or successful execution. Power and settings return real results. */
static inline hc_command_result_t hc_control_disposition(const hc_command_t *c,
    int64_t now, hc_power_context_state_t power, bool ready,
    bool latched, uint32_t generation, uint64_t epoch)
{
    if (!hc_command_valid(c)) return HC_COMMAND_RESULT_INVALID_ARGUMENT;
    if (c->emergency_generation != generation || c->admission_epoch != epoch) return HC_COMMAND_RESULT_SAFETY_BLOCKED;
    if (latched && c->operation != HC_COMMAND_OP_POWER_OFF)
        return HC_COMMAND_RESULT_SAFETY_BLOCKED;
    if (c->timestamp_us < 0 || now < c->timestamp_us) return HC_COMMAND_RESULT_FAILED;
    if (now - c->timestamp_us >= HC_COMMAND_TTL_US) return HC_COMMAND_RESULT_EXPIRED;
    if (power == HC_CONTEXT_FAULT) return HC_COMMAND_RESULT_FAULT_BLOCKED;
    if (!ready || power == HC_CONTEXT_BOOT || power == HC_CONTEXT_UNKNOWN)
        return HC_COMMAND_RESULT_NOT_READY;

    hc_command_operation_t op = c->operation;
    if (op == HC_COMMAND_OP_OTA_START) return HC_COMMAND_RESULT_UNSUPPORTED;
    if (op == HC_COMMAND_OP_POWER_TOGGLE) {
        if (power == HC_CONTEXT_STARTING || power == HC_CONTEXT_STOPPING)
            return HC_COMMAND_RESULT_BUSY;
        if (power == HC_CONTEXT_EMERGENCY) return HC_COMMAND_RESULT_SAFETY_BLOCKED;
        op = power == HC_CONTEXT_ACTIVE ? HC_COMMAND_OP_POWER_OFF : HC_COMMAND_OP_POWER_ON;
    }
    if (op == HC_COMMAND_OP_POWER_ON) {
        if (power == HC_CONTEXT_ACTIVE || power == HC_CONTEXT_STARTING)
            return HC_COMMAND_RESULT_NO_CHANGE;
        if (power == HC_CONTEXT_STOPPING) return HC_COMMAND_RESULT_BUSY;
        if (power == HC_CONTEXT_EMERGENCY) return HC_COMMAND_RESULT_SAFETY_BLOCKED;
        return HC_COMMAND_RESULT_ACCEPTED;
    }
    if (op == HC_COMMAND_OP_POWER_OFF) {
        if (power == HC_CONTEXT_STANDBY || power == HC_CONTEXT_STOPPING ||
            power == HC_CONTEXT_EMERGENCY) return HC_COMMAND_RESULT_NO_CHANGE;
        if (power == HC_CONTEXT_STARTING) return HC_COMMAND_RESULT_BUSY;
        return HC_COMMAND_RESULT_ACCEPTED;
    }
    if (power == HC_CONTEXT_EMERGENCY) return HC_COMMAND_RESULT_SAFETY_BLOCKED;
    if (power == HC_CONTEXT_STARTING || power == HC_CONTEXT_STOPPING)
        return HC_COMMAND_RESULT_BUSY;
    if (power == HC_CONTEXT_STANDBY) return HC_COMMAND_RESULT_INVALID_STATE;
    return HC_COMMAND_RESULT_ACCEPTED;
}

static inline hc_control_state_t hc_control_initial_state(int64_t now, bool inactive_ok)
{
    return (hc_control_state_t){
        .revision = 1, .timestamp_us = now, .valid = true,
        .control_status = inactive_ok ? HC_SUBSYSTEM_DEGRADED : HC_SUBSYSTEM_FAILED,
        .power_status = inactive_ok ? HC_SUBSYSTEM_NOT_INITIALIZED : HC_SUBSYSTEM_FAILED,
        .standby = inactive_ok, .settings_valid = true,
        .desired_brightness = HC_CONTROL_DEFAULT_BRIGHTNESS,
        .desired_animation_id = HC_CONTROL_DEFAULT_ANIMATION_ID,
        .desired_parameter = HC_CONTROL_DEFAULT_CCT_K,
        .desired_settings_revision = 1, .desired_settings_timestamp_us = now,
        /* Inactive GPIO commands succeeded at bootstrap. No confirmed user TX. */
        .measurement_context = {
            .valid = inactive_ok, .power_state = inactive_ok ? HC_CONTEXT_STANDBY : HC_CONTEXT_FAULT,
            .power_context_revision = 1, .settings_revision = 1,
        },
    };
}

#endif
