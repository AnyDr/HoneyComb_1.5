#include "hc_emergency.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hc_snapshots.h"
#include "hc_tasks.h"

static portMUX_TYPE s_emergency_lock = portMUX_INITIALIZER_UNLOCKED;
static hc_emergency_state_t s_emergency;
static bool s_initialized;

bool hc_emergency_init(void)
{
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_emergency_lock);
    s_emergency = (hc_emergency_state_t){
        .timestamp_us = now,
        .reason = HC_EMERGENCY_NONE,
    };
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
        state = s_emergency;
    }
    portEXIT_CRITICAL(&s_emergency_lock);
    if (!ok) {
        return false;
    }

    /* Always notify when the handle exists, even for an already-latched
     * emergency. Control also checks the latch before its first wait. */
    TaskHandle_t control = hc_tasks_get_notification_handle(HC_TASK_CONTROL);
    if (control != NULL) {
        xTaskNotifyIndexed(control, HC_NOTIFY_INDEX,
                           HC_NOTIFY_CONTROL_EMERGENCY, eSetBits);
    }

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
