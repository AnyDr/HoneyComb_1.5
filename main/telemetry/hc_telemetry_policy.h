#ifndef HC_TELEMETRY_POLICY_H
#define HC_TELEMETRY_POLICY_H

#include "hc_types.h"
#include "current_sensor_config.h"
#include "temperature_sensor_config.h"

static inline hc_acquisition_mode_t hc_acquisition_mode(bool enabled, bool initialized,
                                                        bool failed, bool accelerated)
{
    if (!enabled) return HC_ACQUISITION_DISABLED;
    if (!initialized || failed) return HC_ACQUISITION_RETRY;
    return accelerated ? HC_ACQUISITION_ACCELERATED : HC_ACQUISITION_NORMAL;
}

static inline bool hc_context_equal(const hc_measurement_context_t *a,
                                    const hc_measurement_context_t *b)
{
    return a->valid == b->valid && a->power_state == b->power_state &&
        a->power_context_revision == b->power_context_revision &&
        a->power_completion_revision == b->power_completion_revision &&
        a->settings_revision == b->settings_revision &&
        a->confirmed_settings_revision == b->confirmed_settings_revision &&
        a->presentation_valid == b->presentation_valid &&
        a->settings_pending == b->settings_pending && a->brightness == b->brightness &&
        a->effect_id == b->effect_id && a->parameter == b->parameter;
}

static inline bool hc_context_valid(const hc_measurement_context_t *c)
{
    return c && c->valid && c->power_state > HC_CONTEXT_UNKNOWN &&
        c->power_state <= HC_CONTEXT_FAULT &&
        (!c->presentation_valid || c->confirmed_settings_revision <= c->settings_revision);
}

static inline bool hc_context_settled(const hc_measurement_context_t *c)
{
    return hc_context_valid(c) && !c->settings_pending &&
        (c->power_state == HC_CONTEXT_STANDBY ||
         (c->power_state == HC_CONTEXT_ACTIVE && c->presentation_valid &&
          c->confirmed_settings_revision == c->settings_revision));
}

/* Validity, cache age and protective availability are independent. Grace is
 * measured from RELEASE, not the first read or a failed publication. */
static inline hc_sensor_quality_t hc_sensor_quality(
    bool enabled, bool initialized, bool acquiring, hc_subsystem_status_t status,
    bool attempted, bool result_valid, bool timestamps_valid, int64_t sample_us,
    bool had_success, int64_t last_sample_us, int64_t release_us, int64_t now,
    int64_t freshness_us, int64_t overdue_us, int64_t grace_us)
{
    hc_sensor_quality_t q = {0};
    if (!enabled) { q.health = HC_SENSOR_DISABLED; return q; }
    if (release_us < 0 || now < release_us || (attempted && !timestamps_valid) ||
        (had_success && (last_sample_us < release_us || last_sample_us > now))) {
        q.health = HC_SENSOR_INVALID_TIMESTAMP;
        q.overdue = true;
        return q;
    }
    q.initial_grace = !had_success && now - release_us < grace_us;
    q.overdue = had_success ? now - last_sample_us >= overdue_us : !q.initial_grace;
    q.valid = initialized && attempted && result_valid;
    q.fresh = q.valid && now - sample_us < freshness_us;
    q.usable = q.valid && !q.overdue;
    if ((!initialized && status == HC_SUBSYSTEM_DEGRADED) || (attempted && !q.valid))
        q.health = HC_SENSOR_ACQUISITION_FAILED;
    else if (!initialized) q.health = HC_SENSOR_INITIALIZING;
    else if (q.valid && !q.fresh) q.health = HC_SENSOR_STALE;
    else if (acquiring) q.health = HC_SENSOR_ACQUIRING;
    else q.health = q.valid ? HC_SENSOR_HEALTHY : HC_SENSOR_NOT_SAMPLED;
    return q;
}

static inline hc_sensor_quality_t hc_current_quality(const hc_current_channel_t *c,
                                                       int64_t release_us, int64_t now)
{
    const hc_current_measurement_t *a = &c->latest_attempt;
    const bool ordered = a->started_us >= release_us && a->completed_us >= a->started_us &&
        now >= a->completed_us;
    return hc_sensor_quality(c->enabled, c->initialized, c->acquiring, c->status,
        a->available, a->valid && a->calibration_available && c->calibration_available &&
        a->error == 0 && a->valid_samples == HC_CURRENT_SAMPLE_COUNT &&
        !a->failed_samples && !a->saturated,
        ordered, a->completed_us, c->last_success.available, c->last_success.completed_us,
        release_us, now, HC_CURRENT_CACHE_MAX_AGE_US, HC_CURRENT_SAFETY_OVERDUE_US,
        HC_CURRENT_INITIAL_GRACE_US);
}

static inline hc_sensor_quality_t hc_temperature_quality(const hc_temperature_channel_t *c,
                                                           int64_t release_us, int64_t now)
{
    const hc_temperature_measurement_t *a = &c->latest_attempt;
    const bool ordered = a->started_us >= release_us && a->completed_us >= a->started_us &&
        now >= a->completed_us && (!a->valid || (a->sampled_valid &&
        a->sampled_us >= a->started_us && a->sampled_us <= a->completed_us));
    return hc_sensor_quality(c->enabled, c->initialized, c->acquiring, c->status,
        a->available, a->valid && a->error == 0 && a->sensor_status == HC_DS18B20_OK &&
        a->temperature_q4 >= -55 * 16 && a->temperature_q4 <= 125 * 16,
        ordered, a->sampled_us, c->last_success.available,
        c->last_success.sampled_us, release_us, now, HC_TEMPERATURE_CACHE_MAX_AGE_US,
        HC_TEMPERATURE_SAFETY_OVERDUE_US, HC_TEMPERATURE_INITIAL_GRACE_US);
}

static inline bool hc_quality_equal(hc_sensor_quality_t a, hc_sensor_quality_t b)
{
    return a.health == b.health && a.valid == b.valid && a.fresh == b.fresh &&
        a.overdue == b.overdue && a.usable == b.usable && a.initial_grace == b.initial_grace;
}

#endif
