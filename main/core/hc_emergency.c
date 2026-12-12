#include "hc_emergency.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hc_snapshots.h"
#include "hc_tasks.h"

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
    s_initialized = true;
    portEXIT_CRITICAL(&s_emergency_lock);
    return true;
}

bool hc_emergency_publish(hc_emergency_reason_t reason)
{
    /* Safety-owned task-context API. No ISR or external producer may use it. */
    if (reason == HC_EMERGENCY_NONE) {
        return false;
    }
    const int64_t now = esp_timer_get_time();
    hc_emergency_state_t state;
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = s_initialized;
    if (ok) {
        if (!s_emergency.latched) {
            s_emergency.latched = true;
            s_emergency.generation++;
            s_emergency.timestamp_us = now;
            s_emergency.reason = reason;
        }
        s_tx_permission = false; /* Do not release an existing reservation. */
        state = s_emergency;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (!ok) {
        return false;
    }

    /* Notify both owners before any diagnostic mutex. Existing DMA ownership
     * is retained until its matching result, irrespective of the latch. */
    notify_task(HC_TASK_CONTROL, HC_NOTIFY_CONTROL_EMERGENCY);
    notify_task(HC_TASK_RENDER, HC_NOTIFY_RENDER_REVOKE);

    /* A diagnostic projection of the authoritative latch, written by Safety
     * through this API. Never delay the Control notification on this mutex. */
    const hc_safety_snapshot_t snapshot = {
        .timestamp_us = state.timestamp_us,
        .revision = state.generation,
        .emergency_latched = state.latched,
        .reason = state.reason,
        .safety_status = HC_SUBSYSTEM_UNIMPLEMENTED,
    };
    (void)hc_snapshots_publish_safety(&snapshot);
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

/* Called under s_emergency_lock only. Reservation and revocation have the
 * same linearization point. The lock is never held across an SDK call. */
static bool allowed_locked(void)
{
    return s_initialized && s_tx_permission && !s_emergency.latched && s_render_fault.count == 0U;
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
        !s_tx_reserved && !s_emergency.latched && s_render_fault.count == 0U;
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
        !s_tx_reserved && !s_emergency.latched && !s_render_fault.count;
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
        !s_tx_reserved && !s_emergency.latched && !s_render_fault.count;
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

bool hc_tx_admission_allowed(void)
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
    portEXIT_CRITICAL(&s_emergency_lock);
    return ok;
}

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
