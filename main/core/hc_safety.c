#include "hc_safety.h"

#include "esp_timer.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "hc_tasks.h"
#include "hc_telemetry_policy.h"
#include "safety_config.h"
#include "hc_recovery_policy.h"

typedef struct {
    hc_sensor_quality_t quality;
    bool available;
    uint64_t sequence;
    int64_t sample_us, completion_us, value;
    int64_t recovery, warning, critical, gap_us;
} observation_t;

typedef struct {
    int64_t first_critical_us;
    int64_t attempt_sample_us, attempt_completion_us;
} channel_runtime_t;

/* Single Safety owner. Keep the bounded copy off the 3072 B task stack. */
static hc_telemetry_snapshot_t s_telemetry;
static hc_safety_snapshot_t s_snapshot;
static channel_runtime_t s_current, s_temperature;
static uint32_t s_render_fault_count, s_power_fault_count;
static int64_t s_previous_service_us = -1;

static void reset_confirmation(hc_protection_channel_t *c)
{
    c->pending = false;
    c->confirmed = false;
    c->confirming_samples = 0;
    c->confirmation_us = 0;
}

/* Return true only on the first newly qualified confirmation of a window.
 * Cache freshness is not the independent protective overdue deadline. */
static bool evaluate(hc_protection_channel_t *c, channel_runtime_t *r,
                     const observation_t *o, int64_t now)
{
    c->quality = o->quality;
    const bool native_valid = o->available && o->quality.usable &&
        o->sequence != 0 && o->sample_us >= 0 &&
        o->completion_us >= o->sample_us && now >= o->completion_us;
    bool confirmed_now = false;
    if (o->available && o->sequence > c->last_sequence) {
        const bool contiguous = c->last_sequence != UINT64_MAX &&
            o->sequence == c->last_sequence + 1U;
        c->last_sequence = o->sequence;
        r->attempt_sample_us = o->sample_us;
        r->attempt_completion_us = o->completion_us;
        c->qualified = native_valid && now - o->sample_us <= o->gap_us &&
            (c->last_completion_us < 0 ||
             (o->sample_us > c->last_sample_us && o->completion_us > c->last_completion_us));
        if (!contiguous || !c->qualified) reset_confirmation(c);
        if (c->qualified) {
            if (o->value <= o->recovery) c->warning = false;
            else if (o->value >= o->warning) c->warning = true;

            if (o->value < o->critical) {
                reset_confirmation(c);
            } else {
                if (!c->pending || o->sample_us - c->last_sample_us > o->gap_us) {
                    reset_confirmation(c);
                    r->first_critical_us = o->sample_us;
                    c->pending = true;
                }
                if (c->confirming_samples != UINT32_MAX) ++c->confirming_samples;
                c->confirmation_us = (uint64_t)(o->sample_us - r->first_critical_us);
                if (!c->confirmed && c->confirmation_us >= HC_SAFETY_CONFIRM_US) {
                    c->confirmed = true;
                    confirmed_now = true;
                }
            }
            c->last_sample_us = o->sample_us;
            c->last_completion_us = o->completion_us;
        }
    } else if (!native_valid || o->sequence != c->last_sequence ||
               o->sample_us != r->attempt_sample_us ||
               o->completion_us != r->attempt_completion_us) {
        /* Invalid, regressed or inconsistent duplicate cannot renew a sample. */
        c->qualified = false;
        reset_confirmation(c);
    }

    /* A timer can end a pending window, never confirm one. */
    if (c->pending && (now < c->last_completion_us ||
        now - c->last_completion_us > o->gap_us)) reset_confirmation(c);
    if (!native_valid || !c->qualified) c->condition = HC_PROTECTION_UNAVAILABLE;
    else if (c->confirmed) c->condition = HC_PROTECTION_CONFIRMED;
    else if (c->pending) c->condition = HC_PROTECTION_PENDING;
    else if (c->warning) c->condition = HC_PROTECTION_WARNING;
    else c->condition = HC_PROTECTION_NORMAL;
    return confirmed_now;
}

static void freeze_trip(const hc_emergency_state_t *e)
{
    if (s_snapshot.trip.valid || !e->latched) return;
    const hc_current_measurement_t *c = &s_telemetry.current.latest_attempt;
    const hc_temperature_measurement_t *t = &s_telemetry.temperature.latest_attempt;
    s_snapshot.trip = (hc_safety_trip_t){
        .valid = true, .accepted_us = e->timestamp_us,
        .current_valid = s_snapshot.current.qualified && s_snapshot.current.quality.fresh,
        .temperature_valid = s_snapshot.temperature.qualified && s_snapshot.temperature.quality.fresh,
        .current_sample_us = c->completed_us, .temperature_sample_us = t->sampled_us,
        .current_ua = c->current_ua, .temperature_q4 = t->temperature_q4,
        .current_quality = s_snapshot.current.quality, .temperature_quality = s_snapshot.temperature.quality,
        .current_extrapolated = c->extrapolated, .current_context_changed = c->context_changed,
    };
}

/* Observe mandatory owners independently of snapshots and Monitor. Keep the
 * first missed deadline retained even if the task later resumes. */
static void observe_progress(void)
{
    const hc_task_id_t mandatory[] = {HC_TASK_SAFETY, HC_TASK_CONTROL, HC_TASK_TELEMETRY, HC_TASK_RENDER};
    uint32_t faults = 0;
    for (unsigned i = 0; i < sizeof(mandatory) / sizeof(mandatory[0]); ++i)
        if (hc_tasks_progress_failed(HC_TASK_SAFETY, mandatory[i]))
            faults |= UINT32_C(1) << mandatory[i];
    if ((faults & ~s_snapshot.progress_faults) &&
        hc_emergency_publish(HC_EMERGENCY_TASK_PROGRESS))
        s_snapshot.progress_faults |= faults;
    s_snapshot.optional_progress_faults =
        hc_tasks_progress_failed(HC_TASK_SAFETY, HC_TASK_MONITOR) ?
        UINT32_C(1) << HC_TASK_MONITOR : 0;
}

static void recovery_service(const hc_emergency_state_t *e, int64_t now, bool copied)
{
    s_snapshot.recovery_eligible = false;
    s_snapshot.recovery_blockers = 0;
    if (!e->latched) return;
    hc_control_state_t control;
    hc_render_snapshot_t render;
    const bool cv = hc_snapshots_get_control(&control);
    const bool rv = hc_snapshots_get_render_metrics(&render);
    const uint32_t recoverable = (UINT32_C(1) << HC_EMERGENCY_OVERCURRENT) |
                                 (UINT32_C(1) << HC_EMERGENCY_OVERTEMPERATURE);
    const bool critical = (e->cause_flags & ~recoverable) != 0 ||
        s_snapshot.progress_faults || s_power_fault_count || s_render_fault_count;
    /* A configurable interlock may require a matching alarm event to
     * have finished. Unavailable/stale Input never proves completion. */
    bool alarm_clear = false;
#if HC_SAFETY_RESTART_WAIT_FOR_ALARM
    hc_input_metrics_t input;
    alarm_clear = hc_tasks_get_input_metrics(&input) && input.valid &&
        input.buzzer_available && input.alarm_event_valid &&
        input.alarm_event_us == e->timestamp_us && !input.alarm_active &&
        input.timestamp_us >= e->timestamp_us && now >= input.timestamp_us &&
        now - input.timestamp_us < HC_INPUT_PROGRESS_TIMEOUT_US;
#endif
    const uint32_t blockers = hc_recovery_blockers(now, e->timestamp_us,
        e->generation, &s_snapshot.shutdown, cv ? &control : NULL,
        rv ? &render : NULL, copied ? &s_telemetry : NULL, &s_snapshot,
        hc_tasks_mandatory_progress_ready(), !hc_tx_admission_allowed(), critical, alarm_clear);
    s_snapshot.recovery_blockers = blockers;
    s_snapshot.recovery_eligible = blockers == 0;
    hc_recovery_record_t request;
    if (hc_recovery_get(&request)) {
        if (request.status == HC_RECOVERY_PENDING || request.status == HC_RECOVERY_COMMIT_REQUESTED ||
            (request.status == HC_RECOVERY_PROVISIONAL && blockers))
            (void)hc_recovery_resolve(&request.command, blockers);
        if (hc_recovery_get(&request)) {
            s_snapshot.recovery_requests = request.requests;
            s_snapshot.recovery_denied = request.denied;
            s_snapshot.recovery_provisional = request.provisional;
            s_snapshot.recovery_cancelled = request.cancelled;
            s_snapshot.recovery_committed = request.committed;
            s_snapshot.recovery_consumed = request.consumed;
        }
    }
}

void hc_safety_service(void)
{
    /* get_telemetry is zero-wait and does not change the retained copy on failure. */
    const bool input_copied = hc_snapshots_get_telemetry(&s_telemetry);
    if (!input_copied && s_snapshot.input_read_errors != UINT32_MAX)
        ++s_snapshot.input_read_errors;
    const int64_t now = esp_timer_get_time();
    if (s_previous_service_us < 0) {
        s_snapshot.current.last_completion_us = -1;
        s_snapshot.temperature.last_completion_us = -1;
        s_snapshot.current.last_sample_us = -1;
        s_snapshot.temperature.last_sample_us = -1;
    } else if (now >= s_previous_service_us) {
        s_snapshot.service_interval_us = (uint64_t)(now - s_previous_service_us);
        if (s_snapshot.service_interval_us > s_snapshot.max_service_interval_us)
            s_snapshot.max_service_interval_us = s_snapshot.service_interval_us;
    } else {
        /* Clock regression is not valid progress or a qualified measurement. */
        s_snapshot.current.qualified = s_snapshot.temperature.qualified = false;
        reset_confirmation(&s_snapshot.current);
        reset_confirmation(&s_snapshot.temperature);
    }
    const bool clock_valid = now >= 0 && now >= s_previous_service_us;
    if (clock_valid) s_previous_service_us = now;

    const hc_current_channel_t *c = &s_telemetry.current;
    const hc_temperature_channel_t *t = &s_telemetry.temperature;
    const bool copied = clock_valid && s_telemetry.revision != 0 &&
        s_telemetry.timestamp_us >= s_telemetry.release_us && s_telemetry.timestamp_us <= now;
    const hc_sensor_quality_t unavailable = {.health = HC_SENSOR_INITIALIZING};
    observation_t o = {
        .quality = copied ? hc_current_quality(c, s_telemetry.release_us, now) : unavailable,
        .available = copied && c->latest_attempt.available,
        .sequence = c->latest_attempt.sequence, .sample_us = c->latest_attempt.completed_us,
        .completion_us = c->latest_attempt.completed_us, .value = c->latest_attempt.current_ua,
        .recovery = (int64_t)HC_SAFETY_CURRENT_RECOVERY_MA * 1000,
        .warning = (int64_t)HC_SAFETY_CURRENT_WARNING_MA * 1000,
        .critical = (int64_t)HC_SAFETY_CURRENT_CRITICAL_MA * 1000,
        .gap_us = HC_SAFETY_CURRENT_GAP_US,
    };
    const bool current_trip = evaluate(&s_snapshot.current, &s_current, &o, now);
    o = (observation_t){
        .quality = copied ? hc_temperature_quality(t, s_telemetry.release_us, now) : unavailable,
        .available = copied && t->latest_attempt.available,
        .sequence = t->latest_attempt.sequence, .sample_us = t->latest_attempt.sampled_us,
        .completion_us = t->latest_attempt.completed_us,
        .value = (int64_t)t->latest_attempt.temperature_q4 * 10,
        .recovery = (int64_t)HC_SAFETY_TEMPERATURE_RECOVERY_DC * 16,
        .warning = (int64_t)HC_SAFETY_TEMPERATURE_WARNING_DC * 16,
        .critical = (int64_t)HC_SAFETY_TEMPERATURE_CRITICAL_DC * 16,
        .gap_us = HC_SAFETY_TEMPERATURE_GAP_US,
    };
    const bool temperature_trip = evaluate(&s_snapshot.temperature, &s_temperature, &o, now);

    /* Authoritative retained Render fault is independent of diagnostic copy. */
    hc_render_fault_t fault;
    if (hc_render_fault_get(&fault) && fault.count > s_render_fault_count) {
        if (hc_emergency_publish(HC_EMERGENCY_RENDER_FAULT)) s_render_fault_count = fault.count;
    }
    hc_power_fault_t power_fault;
    if (hc_power_fault_get(&power_fault) && power_fault.count > s_power_fault_count) {
        if (hc_emergency_publish(HC_EMERGENCY_POWER_FAULT)) s_power_fault_count = power_fault.count;
    }
    if (current_trip) (void)hc_emergency_publish(HC_EMERGENCY_OVERCURRENT);
    if (temperature_trip) (void)hc_emergency_publish(HC_EMERGENCY_OVERTEMPERATURE);

    observe_progress();
    hc_emergency_state_t emergency;
    const bool latch_valid = hc_emergency_get(&emergency);
    if (latch_valid) {
        s_snapshot.emergency_latched = emergency.latched;
        s_snapshot.reason = emergency.reason;
        if (emergency.generation != s_snapshot.emergency_generation) {
            s_snapshot.trip = (hc_safety_trip_t){0};
            s_snapshot.shutdown = (hc_shutdown_record_t){0};
        }
        s_snapshot.emergency_generation = emergency.generation;
        s_snapshot.cause_flags = emergency.cause_flags;
        for (unsigned i = 0; i < HC_EMERGENCY_REASON_COUNT; ++i)
            s_snapshot.cause_occurrences[i] = emergency.cause_occurrences[i];
        freeze_trip(&emergency);
        hc_shutdown_record_t shutdown;
        if (emergency.latched && hc_shutdown_record_get(&shutdown) && shutdown.valid &&
            shutdown.generation == emergency.generation) s_snapshot.shutdown = shutdown;
    }
    if (latch_valid) {
        recovery_service(&emergency, now, copied && input_copied);
        /* Safety may have completed final commit in this service pass. */
        hc_emergency_state_t current;
        if (hc_emergency_get(&current)) {
            s_snapshot.emergency_latched = current.latched;
            if (!current.latched) {
                s_snapshot.recovery_eligible = false;
                s_snapshot.recovery_blockers = 0;
            }
        }
        hc_recovery_record_t record;
        if (hc_recovery_get(&record)) {
            s_snapshot.recovery_committed = record.committed;
            s_snapshot.recovery_consumed = record.consumed;
        }
    } else s_snapshot.recovery_eligible = false;
    s_snapshot.acquisition_request_valid = latch_valid && clock_valid;
    s_snapshot.current_accelerated = copied && c->enabled && c->initialized &&
        (s_snapshot.emergency_latched || s_snapshot.current.warning || s_snapshot.current.pending);
    s_snapshot.temperature_accelerated = copied && t->enabled && t->initialized &&
        (s_snapshot.emergency_latched || s_snapshot.temperature.warning || s_snapshot.temperature.pending);
    s_snapshot.safety_status = !latch_valid || !clock_valid || s_snapshot.progress_faults ? HC_SUBSYSTEM_FAILED :
        s_snapshot.optional_progress_faults ? HC_SUBSYSTEM_DEGRADED :
        s_snapshot.current.condition != HC_PROTECTION_UNAVAILABLE &&
        s_snapshot.temperature.condition != HC_PROTECTION_UNAVAILABLE ? HC_SUBSYSTEM_READY : HC_SUBSYSTEM_DEGRADED;
    (void)hc_tasks_mark_safety_status(s_snapshot.safety_status);
    s_snapshot.timestamp_us = now;
    if (s_snapshot.revision != UINT32_MAX) ++s_snapshot.revision;
    if (!hc_snapshots_publish_safety(&s_snapshot) && s_snapshot.publication_errors != UINT32_MAX)
        ++s_snapshot.publication_errors;
}
