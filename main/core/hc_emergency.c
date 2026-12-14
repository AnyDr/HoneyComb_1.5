#include "hc_emergency.h"

#include <stddef.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hc_tasks.h"
#include "hc_control_policy.h"

_Static_assert(HC_EMERGENCY_REASON_COUNT <= 32, "Emergency cause mask width");

static portMUX_TYPE s_emergency_lock = portMUX_INITIALIZER_UNLOCKED;
static hc_emergency_state_t s_emergency;
static bool s_initialized;
/* No production grant path. Only an explicitly selected isolated test can grant. */
static bool s_tx_permission, s_tx_reserved;
#if HC_DIAG_TEST_BLACK_FRAME_TX
static bool s_black_granted, s_black_reserved_once;
static int64_t s_black_deadline_us;
#endif
#if HC_DIAG_TEST_STATIC_DIRTY
static bool s_static_granted, s_static_done;
static unsigned s_static_reservations;
static int64_t s_static_deadline_us;
#endif
#if HC_DIAG_TEST_DYNAMIC_30FPS
static bool s_dynamic_granted;
static int64_t s_dynamic_deadline_us;
#endif
static hc_render_fault_t s_render_fault;
static hc_power_fault_t s_power_fault;
static hc_shutdown_record_t s_shutdown, s_incident_shutdown;

/* Same admission lock as cause publication. Do not wrap revision. */
static void incident_changed_locked(void)
{
    if (s_emergency.incident_revision != UINT64_MAX) ++s_emergency.incident_revision;
}

/* Compare fields, not native padding. Only actual changes advance revision. */
static bool shutdown_equal(const hc_shutdown_record_t *a, const hc_shutdown_record_t *b)
{
    return a->valid==b->valid && a->complete==b->complete &&
        a->already_inactive==b->already_inactive && a->oe_attempted==b->oe_attempted &&
        a->gate_attempted==b->gate_attempted && a->oe_retry_attempted==b->oe_retry_attempted &&
        a->generation==b->generation && a->faults==b->faults &&
        a->accepted_us==b->accepted_us && a->started_us==b->started_us &&
        a->oe_command_us==b->oe_command_us && a->gate_command_us==b->gate_command_us &&
        a->completed_us==b->completed_us && a->oe_error==b->oe_error &&
        a->gate_error==b->gate_error && a->oe_retry_error==b->oe_retry_error;
}
static hc_recovery_record_t s_recovery;

/* Under s_emergency_lock only. Counters track distinct status transitions,
 * not repeated polling or repeated fault notification. */
static void recovery_status_locked(hc_recovery_status_t status)
{
    if (s_recovery.status == status) return;
    s_recovery.status = status;
    uint32_t *count = NULL;
    switch (status) {
    case HC_RECOVERY_PENDING: count = &s_recovery.requests; break;
    case HC_RECOVERY_DENIED: count = &s_recovery.denied; break;
    case HC_RECOVERY_PROVISIONAL: count = &s_recovery.provisional; break;
    case HC_RECOVERY_CANCELLED: count = &s_recovery.cancelled; break;
    case HC_RECOVERY_COMMITTED: count = &s_recovery.committed; break;
    case HC_RECOVERY_CONSUMED: count = &s_recovery.consumed; break;
    default: break;
    }
    if (count && *count != UINT32_MAX) ++*count;
}

static bool owned_by(hc_task_id_t id)
{
    const TaskHandle_t owner = hc_tasks_get_notification_handle(id);
    return owner != NULL && xTaskGetCurrentTaskHandle() == owner;
}

static void notify_task(hc_task_id_t id, uint32_t bits)
{
    TaskHandle_t task = hc_tasks_get_notification_handle(id);
    if (task != NULL) xTaskNotifyIndexed(task, HC_NOTIFY_INDEX, bits, eSetBits);
}

bool hc_emergency_init(void)
{
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    if (s_initialized) {
        portEXIT_CRITICAL(&s_emergency_lock);
        return false;
    }
    s_emergency = (hc_emergency_state_t){
        .timestamp_us = now,
        .reason = HC_EMERGENCY_NONE,
    };
    s_tx_permission = false;
    s_tx_reserved = false;
    s_render_fault = (hc_render_fault_t){0};
    s_power_fault = (hc_power_fault_t){0};
    s_shutdown = (hc_shutdown_record_t){0};
    s_incident_shutdown = (hc_shutdown_record_t){0};
    s_recovery = (hc_recovery_record_t){0};
    s_initialized = true;
    portEXIT_CRITICAL(&s_emergency_lock);
    return true;
}

bool hc_emergency_publish(hc_emergency_reason_t reason)
{
    /* Safety owns the latch; no diagnostic mutex or I/O on this path. */
    if (reason <= HC_EMERGENCY_NONE || reason >= HC_EMERGENCY_REASON_COUNT ||
        !owned_by(HC_TASK_SAFETY)) return false;
    const int64_t now = esp_timer_get_time();
    if (now < 0) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    bool first = false;
    if (ok) {
        if (!s_emergency.latched) {
            first = true;
            s_emergency.latched = true;
            if (s_emergency.generation != UINT32_MAX) ++s_emergency.generation;
            if (s_emergency.admission_epoch != UINT64_MAX) ++s_emergency.admission_epoch;
            s_emergency.timestamp_us = now;
            s_emergency.clear_time_valid = false;
            s_emergency.clear_timestamp_us = 0;
            s_incident_shutdown = (hc_shutdown_record_t){0};
            s_emergency.reason = reason;
            s_emergency.cause_flags = 0;
            for (unsigned i = 0; i < HC_EMERGENCY_REASON_COUNT; ++i)
                s_emergency.cause_occurrences[i] = 0;
        }
        s_emergency.cause_flags |= UINT32_C(1) << (unsigned)reason;
        if (s_emergency.cause_occurrences[reason] != UINT32_MAX)
            ++s_emergency.cause_occurrences[reason];
        incident_changed_locked();
        s_tx_permission = false; /* Do not release an existing reservation. */
        if (s_recovery.status == HC_RECOVERY_PENDING || s_recovery.status == HC_RECOVERY_PROVISIONAL ||
            s_recovery.status == HC_RECOVERY_COMMIT_REQUESTED || s_recovery.status == HC_RECOVERY_COMMITTED)
            recovery_status_locked(HC_RECOVERY_CANCELLED);
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (!ok) return false;

    /* Only the new emergency wakes both owners; subsequent causes are retained
     * without restarting the shutdown. Render faults also close admission locally. */
    if (first) {
        notify_task(HC_TASK_CONTROL, HC_NOTIFY_CONTROL_EMERGENCY);
        notify_task(HC_TASK_RENDER, HC_NOTIFY_RENDER_REVOKE);
        notify_task(HC_TASK_INPUT, HC_NOTIFY_INPUT_EMERGENCY);
    }
    return true;
}

bool hc_emergency_get(hc_emergency_state_t *copy)
{
    if (copy == NULL) {
        return false;
    }
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) {
        *copy = s_emergency;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

hc_command_result_t hc_network_command_admission(hc_command_t *c)
{
    if (!c || c->source != HC_COMMAND_SOURCE_ESPNOW || !c->identifier ||
        !hc_command_valid(c) || !owned_by(HC_TASK_COMMUNICATION))
        return HC_COMMAND_RESULT_INVALID_ARGUMENT;
    const int64_t now = esp_timer_get_time();
    if (now < 0) return HC_COMMAND_RESULT_NOT_READY;

    hc_command_result_t result = HC_COMMAND_RESULT_ACCEPTED;
    portENTER_CRITICAL(&s_emergency_lock);
    if (!s_initialized)
        result = HC_COMMAND_RESULT_NOT_READY;
    else if (c->emergency_generation != s_emergency.generation ||
             c->admission_epoch != s_emergency.admission_epoch ||
             s_emergency.generation == UINT32_MAX || s_emergency.admission_epoch == UINT64_MAX ||
             (s_emergency.latched && c->operation != HC_COMMAND_OP_POWER_OFF &&
              !hc_command_manual_recovery(c)) ||
             (c->recovery_incident_revision &&
              (!s_emergency.latched || c->recovery_incident_revision!=s_emergency.incident_revision ||
               s_emergency.incident_revision==UINT64_MAX || now<=s_emergency.timestamp_us ||
               s_tx_permission || s_tx_reserved)))
        result = HC_COMMAND_RESULT_SAFETY_BLOCKED;
    else if (c->recovery_incident_revision && (uint64_t)now>=c->recovery_permit_deadline_us)
        result = HC_COMMAND_RESULT_EXPIRED;
    else if (c->operation != HC_COMMAND_OP_POWER_OFF &&
             (s_render_fault.count || s_power_fault.count))
        result = HC_COMMAND_RESULT_FAULT_BLOCKED;
    else {
        /* Do not replace expected epoch/generation with a newer value.
         * The exact checked values travel to Control even if a trip races
         * the following zero-wait FIFO send. */
        c->timestamp_us = now;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    return result;
}

/* Called under s_emergency_lock only. Reservation and revocation have the
 * same linearization point. The lock is never held across an SDK call. */
static bool allowed_locked(void)
{
    return s_initialized && s_tx_permission && !s_emergency.latched &&
        s_render_fault.count == 0U && s_power_fault.count == 0U;
}

#if HC_DIAG_TEST_BLACK_FRAME_TX
static bool black_window_open_locked(int64_t now)
{
    return s_black_granted && now >= 0 && now < s_black_deadline_us;
}

bool hc_tx_admission_grant_black_test(int64_t *deadline_us)
{
    if (!deadline_us || !owned_by(HC_TASK_CONTROL)) return false;
    const int64_t now = esp_timer_get_time();
    if (now < 0 || now > INT64_MAX - HC_DIAG_BLACK_FRAME_WINDOW_US) return false;
    const int64_t deadline = now + HC_DIAG_BLACK_FRAME_WINDOW_US;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized && !s_black_granted && !s_tx_permission &&
        !s_tx_reserved && !s_emergency.latched && s_render_fault.count == 0U && !s_power_fault.count;
    if (ok) {
        s_black_granted = true;
        s_black_deadline_us = deadline;
        s_tx_permission = true;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) {
        *deadline_us = deadline;
        notify_task(HC_TASK_RENDER, HC_NOTIFY_RENDER_STATE); /* wake hint only */
    }
    return ok;
}
#endif

#if HC_DIAG_TEST_STATIC_DIRTY
static bool static_window_open_locked(int64_t now)
{
    return s_static_granted && now >= 0 && now < s_static_deadline_us;
}

bool hc_tx_admission_grant_static_test(int64_t *deadline_us)
{
    if (!deadline_us || !owned_by(HC_TASK_CONTROL)) return false;
    const int64_t now = esp_timer_get_time();
    if (now < 0 || now > INT64_MAX - HC_DIAG_STATIC_WINDOW_US) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized && !s_static_granted && !s_tx_permission &&
        !s_tx_reserved && !s_emergency.latched && !s_render_fault.count && !s_power_fault.count;
    if (ok) {
        s_static_granted = true;
        s_static_deadline_us = now + HC_DIAG_STATIC_WINDOW_US;
        s_tx_permission = true;
        *deadline_us = s_static_deadline_us;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_RENDER, HC_NOTIFY_RENDER_STATE);
    return ok;
}

bool hc_tx_admission_static_status(int64_t *deadline_us, bool *done)
{
    if (!deadline_us || !done) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized && s_static_granted;
    if (ok) { *deadline_us = s_static_deadline_us; *done = s_static_done; }
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

bool hc_tx_admission_static_done(void)
{
    if (!owned_by(HC_TASK_RENDER)) return false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = allowed_locked() && static_window_open_locked(now) &&
        now >= s_static_deadline_us - HC_DIAG_STATIC_WINDOW_US + 6 * HC_DIAG_STATIC_STEP_US &&
        !s_static_done && !s_tx_reserved && s_static_reservations == HC_DIAG_STATIC_FRAMES;
    if (ok) s_static_done = true;
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_CONTROL, HC_NOTIFY_CONTROL_RENDER_COMPLETION);
    return ok;
}
#endif

#if HC_DIAG_TEST_DYNAMIC_30FPS
static bool dynamic_window_open_locked(int64_t now)
{
    return s_dynamic_granted && now >= 0 && now < s_dynamic_deadline_us;
}

bool hc_tx_admission_grant_dynamic_test(int64_t *deadline_us)
{
    if (!deadline_us || !owned_by(HC_TASK_CONTROL)) return false;
    const int64_t now = esp_timer_get_time();
    if (now < 0 || now > INT64_MAX - HC_DIAG_DYNAMIC_WINDOW_US) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized && !s_dynamic_granted && !s_tx_permission &&
        !s_tx_reserved && !s_emergency.latched && !s_render_fault.count && !s_power_fault.count;
    if (ok) {
        s_dynamic_granted = true;
        s_dynamic_deadline_us = now + HC_DIAG_DYNAMIC_WINDOW_US;
        s_tx_permission = true;
        *deadline_us = s_dynamic_deadline_us;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_RENDER, HC_NOTIFY_RENDER_STATE);
    return ok;
}
#endif

static bool read_authority(hc_emergency_state_t *copy, bool *tx_permission)
{
#if HC_DIAG_TEST_BLACK_FRAME_TX || HC_DIAG_TEST_STATIC_DIRTY || HC_DIAG_TEST_DYNAMIC_30FPS
    const int64_t now = esp_timer_get_time();
#endif
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = allowed_locked()
#if HC_DIAG_TEST_BLACK_FRAME_TX
        && black_window_open_locked(now)
#elif HC_DIAG_TEST_STATIC_DIRTY
        && static_window_open_locked(now)
#elif HC_DIAG_TEST_DYNAMIC_30FPS
        && dynamic_window_open_locked(now)
#endif
        ;
    const bool ready = s_initialized;
    if (ready && copy) *copy = s_emergency;
    *tx_permission = ok;
    portEXIT_CRITICAL(&s_emergency_lock);
    return ready;
}

bool hc_emergency_get_authority(hc_emergency_state_t *copy, bool *tx_permission)
{
    return copy && tx_permission && read_authority(copy, tx_permission);
}

bool hc_tx_admission_allowed(void)
{
    bool permission = false;
    (void)read_authority(NULL, &permission);
    return permission;
}

#if !HC_DIAG_ACTIVE_PROFILE
static bool start_allowed_locked(uint32_t generation, uint64_t epoch)
{
    return s_initialized && !s_emergency.latched &&
        s_emergency.generation == generation && s_emergency.admission_epoch == epoch &&
        epoch != UINT64_MAX && !s_tx_permission && !s_tx_reserved &&
        !s_render_fault.count && !s_power_fault.count &&
        s_recovery.status != HC_RECOVERY_COMMITTED;
}

bool hc_tx_admission_start_check(uint32_t generation, uint64_t epoch)
{
    if (!owned_by(HC_TASK_CONTROL)) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = start_allowed_locked(generation, epoch);
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

bool hc_tx_admission_grant(uint32_t generation, uint64_t epoch)
{
    if (!owned_by(HC_TASK_CONTROL)) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = start_allowed_locked(generation, epoch);
    if (ok) s_tx_permission = true;
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_RENDER, HC_NOTIFY_RENDER_STATE);
    return ok;
}
#endif

bool hc_tx_admission_revoke(void)
{
    if (!owned_by(HC_TASK_CONTROL)) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) s_tx_permission = false;
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_RENDER, HC_NOTIFY_RENDER_REVOKE);
    return ok;
}

bool hc_tx_admission_reserve(void)
{
    if (!owned_by(HC_TASK_RENDER)) return false;
#if HC_DIAG_TEST_BLACK_FRAME_TX || HC_DIAG_TEST_STATIC_DIRTY || HC_DIAG_TEST_DYNAMIC_30FPS
    const int64_t now = esp_timer_get_time();
#endif
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = allowed_locked() && !s_tx_reserved
#if HC_DIAG_TEST_BLACK_FRAME_TX
        && black_window_open_locked(now) && !s_black_reserved_once
#elif HC_DIAG_TEST_STATIC_DIRTY
        && static_window_open_locked(now) && !s_static_done && s_static_reservations < HC_DIAG_STATIC_FRAMES
#elif HC_DIAG_TEST_DYNAMIC_30FPS
        && dynamic_window_open_locked(now)
#endif
        ;
    if (ok) {
        s_tx_reserved = true;
#if HC_DIAG_TEST_BLACK_FRAME_TX
        /* Consume the only attempt at reservation, even if SDK rejects it. */
        s_black_reserved_once = true;
#elif HC_DIAG_TEST_STATIC_DIRTY
        ++s_static_reservations; /* attempt consumed even on SDK rejection */
#endif
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

bool hc_tx_admission_release(void)
{
    if (!owned_by(HC_TASK_RENDER)) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized && s_tx_reserved;
    if (ok) s_tx_reserved = false;
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

bool hc_render_fault_publish(hc_render_fault_reason_t reason, int32_t error)
{
    if (reason == HC_RENDER_FAULT_NONE || !owned_by(HC_TASK_RENDER)) return false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) {
        s_tx_permission = false;
        if (s_recovery.status == HC_RECOVERY_PENDING || s_recovery.status == HC_RECOVERY_PROVISIONAL ||
            s_recovery.status == HC_RECOVERY_COMMIT_REQUESTED || s_recovery.status == HC_RECOVERY_COMMITTED)
            recovery_status_locked(HC_RECOVERY_CANCELLED);
        if (s_render_fault.count == 0U) {
            s_render_fault.first_reason = reason;
            s_render_fault.first_error = error;
            s_render_fault.first_timestamp_us = now;
        }
        s_render_fault.last_reason = reason;
        s_render_fault.last_error = error;
        s_render_fault.last_timestamp_us = now;
        if (s_render_fault.count < UINT32_MAX) ++s_render_fault.count;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_SAFETY, HC_NOTIFY_SAFETY_RENDER_FAULT);
    return ok;
}

bool hc_render_fault_get(hc_render_fault_t *copy)
{
    if (copy == NULL) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) *copy = s_render_fault;
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

bool hc_power_fault_publish(uint32_t flags, int32_t error)
{
    if (!flags || !owned_by(HC_TASK_CONTROL)) return false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) {
        s_tx_permission = false;
        if (!s_power_fault.count) {
            s_power_fault.first_error = error;
            s_power_fault.first_timestamp_us = now;
        }
        s_power_fault.flags |= flags;
        if (s_recovery.status == HC_RECOVERY_PENDING || s_recovery.status == HC_RECOVERY_PROVISIONAL ||
            s_recovery.status == HC_RECOVERY_COMMIT_REQUESTED || s_recovery.status == HC_RECOVERY_COMMITTED)
            recovery_status_locked(HC_RECOVERY_CANCELLED);
        if (s_power_fault.count != UINT32_MAX) ++s_power_fault.count;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) {
        notify_task(HC_TASK_RENDER, HC_NOTIFY_RENDER_REVOKE);
        notify_task(HC_TASK_SAFETY, HC_NOTIFY_SAFETY_POWER_FAULT);
    }
    return ok;
}

bool hc_power_fault_get(hc_power_fault_t *copy)
{
    if (!copy) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) *copy = s_power_fault;
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

bool hc_shutdown_record_publish(const hc_shutdown_record_t *record)
{
    if (!record || !record->valid || !owned_by(HC_TASK_CONTROL)) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) {
        s_shutdown = *record;
        if (record->generation && record->generation == s_emergency.generation &&
            record->accepted_us == s_emergency.timestamp_us &&
            !shutdown_equal(record, &s_incident_shutdown)) {
            s_incident_shutdown = *record;
            incident_changed_locked();
        }
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_SAFETY, HC_NOTIFY_SAFETY_SHUTDOWN);
    return ok;
}

bool hc_shutdown_record_get(hc_shutdown_record_t *copy)
{
    if (!copy) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) *copy = s_shutdown;
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

bool hc_incident_shutdown_get(hc_shutdown_record_t *copy)
{
    if (!copy) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) *copy = s_incident_shutdown;
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

/* Receipt timestamp and identity are assigned by the trusted local ingress.
 * The same command cannot be replayed as a new authorization. */
static bool recovery_same(const hc_command_t *c)
{
    const hc_command_t *r = &s_recovery.command;
    return c->source == r->source && c->device_id == r->device_id &&
        c->session_id == r->session_id && c->identifier == r->identifier &&
        c->timestamp_us == r->timestamp_us && c->operation == r->operation &&
        c->origin == r->origin && c->emergency_generation == r->emergency_generation &&
        c->admission_epoch == r->admission_epoch &&
        c->recovery_incident_revision == r->recovery_incident_revision &&
        c->recovery_permit_deadline_us == r->recovery_permit_deadline_us;
}

static bool recovery_live_locked(const hc_command_t *c, int64_t now)
{
    return s_initialized && s_emergency.latched &&
        hc_command_manual_recovery(c) &&
        (!c->recovery_incident_revision ||
         (c->recovery_incident_revision==s_emergency.incident_revision &&
          s_emergency.incident_revision!=UINT64_MAX &&
          c->timestamp_us>=0 && (uint64_t)c->timestamp_us<c->recovery_permit_deadline_us)) &&
        c->emergency_generation == s_emergency.generation &&
        c->admission_epoch == s_emergency.admission_epoch &&
        s_emergency.generation != UINT32_MAX && s_emergency.admission_epoch != UINT64_MAX &&
        c->timestamp_us > s_emergency.timestamp_us && now >= c->timestamp_us &&
        now - c->timestamp_us < HC_COMMAND_TTL_US &&
        !s_render_fault.count && !s_power_fault.count;
}

bool hc_recovery_request(const hc_command_t *c)
{
    if (!c || !owned_by(HC_TASK_CONTROL)) return false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = recovery_live_locked(c, now) &&
        s_recovery.status != HC_RECOVERY_PENDING &&
        s_recovery.status != HC_RECOVERY_PROVISIONAL &&
        s_recovery.status != HC_RECOVERY_COMMIT_REQUESTED &&
        s_recovery.status != HC_RECOVERY_COMMITTED &&
        (s_recovery.status == HC_RECOVERY_NONE ||
         c->timestamp_us > s_recovery.command.timestamp_us);
    if (ok) {
        s_recovery.command = *c;
        s_recovery.blockers = 0;
        recovery_status_locked(HC_RECOVERY_PENDING);
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_SAFETY, HC_NOTIFY_SAFETY_RECOVERY);
    return ok;
}

bool hc_recovery_get(hc_recovery_record_t *copy)
{
    if (!copy) return false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) {
        *copy = s_recovery;
        if ((copy->status == HC_RECOVERY_PENDING || copy->status == HC_RECOVERY_PROVISIONAL ||
             copy->status == HC_RECOVERY_COMMIT_REQUESTED) &&
            !recovery_live_locked(&copy->command, now)) copy->status = HC_RECOVERY_CANCELLED;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

bool hc_recovery_resolve(const hc_command_t *c, uint32_t blockers)
{
    if (!c || !owned_by(HC_TASK_SAFETY)) return false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized && recovery_same(c) &&
        (s_recovery.status == HC_RECOVERY_PENDING || s_recovery.status == HC_RECOVERY_PROVISIONAL ||
         s_recovery.status == HC_RECOVERY_COMMIT_REQUESTED);
    if (ok) {
        s_recovery.blockers = blockers;
        if (!recovery_live_locked(c, now) || s_tx_permission || s_tx_reserved)
            recovery_status_locked(HC_RECOVERY_CANCELLED);
        else if (blockers) recovery_status_locked(HC_RECOVERY_DENIED);
#if !HC_DIAG_ACTIVE_PROFILE
        else if (s_recovery.status == HC_RECOVERY_COMMIT_REQUESTED) {
            /* Safety alone clears the latch, retaining the trip generation,
             * reason and measurements. Invalidate all pre-commit commands. */
            s_emergency.latched = false;
            s_emergency.clear_timestamp_us = now;
            s_emergency.clear_time_valid = true;
            incident_changed_locked();
            ++s_emergency.admission_epoch;
            recovery_status_locked(HC_RECOVERY_COMMITTED);
        }
#endif
        else recovery_status_locked(HC_RECOVERY_PROVISIONAL);
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_CONTROL, HC_NOTIFY_CONTROL_RECOVERY);
    return ok;
}

bool hc_recovery_cancel(const hc_command_t *c)
{
    if (!c || !owned_by(HC_TASK_CONTROL)) return false;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized && recovery_same(c) && s_recovery.status != HC_RECOVERY_NONE &&
        s_recovery.status != HC_RECOVERY_COMMITTED && s_recovery.status != HC_RECOVERY_CONSUMED;
    if (ok && (s_recovery.status == HC_RECOVERY_PENDING || s_recovery.status == HC_RECOVERY_PROVISIONAL ||
               s_recovery.status == HC_RECOVERY_COMMIT_REQUESTED))
        recovery_status_locked(HC_RECOVERY_CANCELLED);
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

#if !HC_DIAG_ACTIVE_PROFILE
bool hc_recovery_request_commit(const hc_command_t *c)
{
    if (!c || !owned_by(HC_TASK_CONTROL)) return false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = recovery_same(c) && s_recovery.status == HC_RECOVERY_PROVISIONAL &&
        recovery_live_locked(c, now) && !s_tx_permission && !s_tx_reserved;
    if (ok) recovery_status_locked(HC_RECOVERY_COMMIT_REQUESTED);
    portEXIT_CRITICAL(&s_emergency_lock);
    if (ok) notify_task(HC_TASK_SAFETY, HC_NOTIFY_SAFETY_RECOVERY);
    return ok;
}

bool hc_recovery_take_commit(const hc_command_t *c, uint64_t *new_epoch)
{
    if (!c || !new_epoch || !owned_by(HC_TASK_CONTROL)) return false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized && recovery_same(c) && s_recovery.status == HC_RECOVERY_COMMITTED &&
        !s_emergency.latched && s_emergency.generation == c->emergency_generation &&
        c->admission_epoch < UINT64_MAX && s_emergency.admission_epoch == c->admission_epoch + 1U &&
        now >= c->timestamp_us && now - c->timestamp_us < HC_COMMAND_TTL_US &&
        !s_tx_permission && !s_tx_reserved && !s_render_fault.count && !s_power_fault.count;
    if (ok) {
        *new_epoch = s_emergency.admission_epoch;
        recovery_status_locked(HC_RECOVERY_CONSUMED);
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}
#endif
