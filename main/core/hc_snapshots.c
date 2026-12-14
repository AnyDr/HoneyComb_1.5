#include "hc_snapshots.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "resource_config.h"
#include "hc_tasks.h"

static SemaphoreHandle_t s_snapshot_mutex;
static hc_control_state_t s_control;
static hc_telemetry_snapshot_t s_telemetry;
static hc_safety_snapshot_t s_safety;
static hc_system_snapshot_t s_system;
static QueueHandle_t s_render_mailbox;
static hc_render_snapshot_t s_render_metrics;
static uint64_t s_render_ack;

bool hc_snapshots_init(void)
{
    s_snapshot_mutex = xSemaphoreCreateMutex();
    s_render_mailbox = xQueueCreate(HC_RENDER_MAILBOX_LENGTH, sizeof(hc_render_state_t));
    if (s_snapshot_mutex == NULL || s_render_mailbox == NULL) {
        return false;
    }

    int64_t now = esp_timer_get_time();

    s_control.revision = 0;
    s_control.timestamp_us = now;
    s_control.valid = true;
    s_control.control_status = HC_SUBSYSTEM_UNIMPLEMENTED;
    s_control.power_status = HC_SUBSYSTEM_NOT_INITIALIZED;
    s_control.standby = true;

    s_telemetry = (hc_telemetry_snapshot_t){.timestamp_us = now,
        .telemetry_status = HC_SUBSYSTEM_UNIMPLEMENTED};

    s_safety.timestamp_us = now;
    s_safety.revision = 0;
    s_safety.emergency_latched = false;
    s_safety.reason = HC_EMERGENCY_NONE;
    s_safety.safety_status = HC_SUBSYSTEM_UNIMPLEMENTED;

    s_system.timestamp_us = now;
    s_system.foundation_revision = 1;
    s_system.led_activation_allowed = false;
    s_system.gpio_inactive_commands_confirmed = false;
    s_system.monitor_status = HC_SUBSYSTEM_NOT_INITIALIZED;
    s_system.foundation_status = HC_SUBSYSTEM_INITIALIZING;

    hc_render_state_t render = {
        .revision = 0,
        .timestamp_us = now,
        .valid = true,
        .tx_permission = false,
        .renderer_status = HC_SUBSYSTEM_UNIMPLEMENTED,
        .transport_status = HC_SUBSYSTEM_NOT_INITIALIZED,
    };
    return xQueueOverwrite(s_render_mailbox, &render) == pdPASS;
}

static bool snapshot_owner(hc_task_id_t id);

bool hc_snapshots_publish_control(const hc_control_state_t *snapshot)
{
    if (!snapshot || !snapshot_owner(HC_TASK_CONTROL) || !s_snapshot_mutex ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) {
        return false;
    }
    s_control = *snapshot;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_get_control(hc_control_state_t *copy)
{
    if (copy == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) {
        return false;
    }
    *copy = s_control;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_publish_render(const hc_render_state_t *snapshot)
{
    if (snapshot == NULL || s_render_mailbox == NULL) {
        return false;
    }
    /* Bootstrap/legacy observation is not a request. Only Control may
     * publish a production request; permission is never carried by IPC. */
    if (snapshot->request_kind != HC_RENDER_REQUEST_NONE &&
        (!snapshot_owner(HC_TASK_CONTROL) || !snapshot->valid ||
         !snapshot->request_revision || !snapshot->settings_revision ||
         !snapshot->power_revision || !snapshot->activation_revision ||
         snapshot->timestamp_us < 0 ||
         (unsigned)snapshot->request_kind > HC_RENDER_REQUEST_BLACK ||
         (snapshot->mandatory && snapshot->request_kind != HC_RENDER_REQUEST_USER &&
          snapshot->request_kind != HC_RENDER_REQUEST_BLACK) ||
         (snapshot->request_kind == HC_RENDER_REQUEST_BLACK && !snapshot->mandatory)))
        return false;
    hc_render_state_t safe = *snapshot;
    safe.tx_permission = false;
    if (xQueueOverwrite(s_render_mailbox, &safe) != pdPASS) {
        return false;
    }
    TaskHandle_t render = hc_tasks_get_notification_handle(HC_TASK_RENDER);
    if (render != NULL) {
        xTaskNotifyIndexed(render, HC_NOTIFY_INDEX, HC_NOTIFY_RENDER_STATE, eSetBits);
    }
    return true;
}

bool hc_snapshots_get_render(hc_render_state_t *copy)
{
    return hc_snapshots_peek_render(copy);
}

bool hc_snapshots_peek_render(hc_render_state_t *copy)
{
    if (copy == NULL || s_render_mailbox == NULL) {
        return false;
    }
    return xQueuePeek(s_render_mailbox, copy, 0) == pdPASS;
}

static bool snapshot_owner(hc_task_id_t id)
{
    const TaskHandle_t owner = hc_tasks_get_notification_handle(id);
    return owner != NULL && xTaskGetCurrentTaskHandle() == owner;
}

bool hc_snapshots_publish_render_metrics(const hc_render_snapshot_t *snapshot)
{
    if (!snapshot || !snapshot_owner(HC_TASK_RENDER) || !s_snapshot_mutex ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) return false;
    /* Retain an unacknowledged endpoint even if a newer ordinary record exists. */
    const hc_render_completion_t held = s_render_metrics.mandatory_completion;
    const bool retain = held.valid && s_render_ack != held.frame_id;
    if (retain && (!snapshot->mandatory_completion.valid ||
                   snapshot->mandatory_completion.frame_id != held.frame_id)) {
        xSemaphoreGive(s_snapshot_mutex);
        return false;
    }
    const bool notify = (snapshot->latest_completion.valid &&
        (!s_render_metrics.latest_completion.valid ||
         snapshot->latest_completion.frame_id != s_render_metrics.latest_completion.frame_id ||
         snapshot->latest_completion.result != s_render_metrics.latest_completion.result)) ||
        snapshot->drained_request_revision != s_render_metrics.drained_request_revision;
    s_render_metrics = *snapshot;
    if (retain) s_render_metrics.mandatory_completion = held;
    xSemaphoreGive(s_snapshot_mutex);
    if (notify) {
        TaskHandle_t control = hc_tasks_get_notification_handle(HC_TASK_CONTROL);
        if (control != NULL)
            xTaskNotifyIndexed(control, HC_NOTIFY_INDEX, HC_NOTIFY_CONTROL_RENDER_COMPLETION, eSetBits);
    }
    return true;
}

bool hc_snapshots_get_render_metrics(hc_render_snapshot_t *copy)
{
    if (!copy || !s_snapshot_mutex || xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) return false;
    *copy = s_render_metrics;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_ack_render_completion(uint64_t frame_id)
{
    if (!frame_id || !snapshot_owner(HC_TASK_CONTROL) || !s_snapshot_mutex ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) return false;
    const bool matches = s_render_metrics.mandatory_completion.valid &&
                         s_render_metrics.mandatory_completion.frame_id == frame_id;
    if (matches) s_render_ack = frame_id;
    xSemaphoreGive(s_snapshot_mutex);
    if (matches) {
        TaskHandle_t render = hc_tasks_get_notification_handle(HC_TASK_RENDER);
        if (render != NULL)
            xTaskNotifyIndexed(render, HC_NOTIFY_INDEX, HC_NOTIFY_RENDER_ACK, eSetBits);
    }
    return matches;
}

bool hc_snapshots_get_render_ack(uint64_t *frame_id)
{
    if (!frame_id || !snapshot_owner(HC_TASK_RENDER) || !s_snapshot_mutex ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) return false;
    *frame_id = s_render_ack;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_publish_telemetry(const hc_telemetry_snapshot_t *snapshot)
{
    if (!snapshot || !snapshot_owner(HC_TASK_TELEMETRY) || !s_snapshot_mutex ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) {
        return false;
    }
    const bool new_attempt = snapshot->current.latest_attempt.sequence != s_telemetry.current.latest_attempt.sequence ||
        snapshot->temperature.latest_attempt.sequence != s_telemetry.temperature.latest_attempt.sequence;
    s_telemetry = *snapshot;
    xSemaphoreGive(s_snapshot_mutex);
    if (new_attempt) {
        TaskHandle_t safety = hc_tasks_get_notification_handle(HC_TASK_SAFETY);
        if (safety != NULL)
            xTaskNotifyIndexed(safety, HC_NOTIFY_INDEX, HC_NOTIFY_SAFETY_TELEMETRY, eSetBits);
    }
    return true;
}

bool hc_snapshots_get_telemetry(hc_telemetry_snapshot_t *copy)
{
    if (copy == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) {
        return false;
    }
    *copy = s_telemetry;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_get_telemetry_inputs(hc_control_state_t *control, hc_safety_snapshot_t *safety)
{
    if (!control || !safety || !snapshot_owner(HC_TASK_TELEMETRY) || !s_snapshot_mutex ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) return false;
    *control = s_control;
    *safety = s_safety;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_publish_safety(const hc_safety_snapshot_t *snapshot)
{
    if (!snapshot || !snapshot_owner(HC_TASK_SAFETY) || !s_snapshot_mutex ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) {
        return false;
    }
    s_safety = *snapshot;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_get_safety(hc_safety_snapshot_t *copy)
{
    if (copy == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, 0) != pdTRUE) {
        return false;
    }
    *copy = s_safety;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_publish_system(const hc_system_snapshot_t *snapshot)
{
    if (snapshot == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_system = *snapshot;
    s_system.led_activation_allowed = false; /* Legacy bootstrap field, not runtime TX admission. */
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

static bool get_system(hc_system_snapshot_t *copy, TickType_t wait)
{
    if (copy == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, wait) != pdTRUE) {
        return false;
    }
    *copy = s_system;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_get_system(hc_system_snapshot_t *copy)
{
    return get_system(copy, portMAX_DELAY);
}

bool hc_snapshots_try_get_system(hc_system_snapshot_t *copy)
{
    return get_system(copy, 0);
}
