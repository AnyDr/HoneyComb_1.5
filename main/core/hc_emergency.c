#include "hc_emergency.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hc_snapshots.h"
#include "hc_tasks.h"

static portMUX_TYPE s_emergency_lock = portMUX_INITIALIZER_UNLOCKED;
static hc_emergency_state_t s_emergency;
static bool s_initialized;
/* No production grant path in M03.D.1. Only a later authorized milestone
 * may give Control a way to set permission true. */
static bool s_tx_permission, s_tx_reserved;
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

bool hc_tx_admission_allowed(void)
{
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = allowed_locked();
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
    portENTER_CRITICAL(&s_emergency_lock);
    const bool ok = allowed_locked() && !s_tx_reserved;
    if (ok) s_tx_reserved = true;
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
