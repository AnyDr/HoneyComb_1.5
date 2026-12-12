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

    s_telemetry.timestamp_us = now;
    s_telemetry.current_timestamp_us = 0;
    s_telemetry.temperature_timestamp_us = 0;
    s_telemetry.current_valid = false;
    s_telemetry.temperature_valid = false;
    s_telemetry.current_a = 0.0f;
    s_telemetry.temperature_c = 0.0f;
    s_telemetry.telemetry_status = HC_SUBSYSTEM_UNIMPLEMENTED;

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

bool hc_snapshots_publish_control(const hc_control_state_t *snapshot)
{
    if (snapshot == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_control = *snapshot;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_get_control(hc_control_state_t *copy)
{
    if (copy == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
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
    /* Foundation mailbox is observational, never an authoritative TX grant. */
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

bool hc_snapshots_publish_telemetry(const hc_telemetry_snapshot_t *snapshot)
{
    if (snapshot == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_telemetry = *snapshot;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_get_telemetry(hc_telemetry_snapshot_t *copy)
{
    if (copy == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    *copy = s_telemetry;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_publish_safety(const hc_safety_snapshot_t *snapshot)
{
    if (snapshot == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_safety = *snapshot;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_get_safety(hc_safety_snapshot_t *copy)
{
    if (copy == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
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
    s_system.led_activation_allowed = false; /* Foundation-only invariant. */
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}

bool hc_snapshots_get_system(hc_system_snapshot_t *copy)
{
    if (copy == NULL || s_snapshot_mutex == NULL ||
        xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    *copy = s_system;
    xSemaphoreGive(s_snapshot_mutex);
    return true;
}
