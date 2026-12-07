#include "hc_bootstrap.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "hc_commands.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "hc_task_entries.h"
#include "hc_tasks.h"
#include "resource_config.h"
#include "system_monitor_config.h"
#include "task_config.h"

#define HC_ACK_SAFETY (1U << HC_TASK_SAFETY)
#define HC_ACK_CONTROL (1U << HC_TASK_CONTROL)
#define HC_ACK_TELEMETRY (1U << HC_TASK_TELEMETRY)
#define HC_ACK_INPUT (1U << HC_TASK_INPUT)
#define HC_ACK_MONITOR (1U << HC_TASK_MONITOR)
#define HC_ACK_RENDER (1U << HC_TASK_RENDER)

#define HC_OP_SAFETY (1U << (6U + HC_TASK_SAFETY))
#define HC_OP_CONTROL (1U << (6U + HC_TASK_CONTROL))
#define HC_OP_TELEMETRY (1U << (6U + HC_TASK_TELEMETRY))
#define HC_OP_INPUT (1U << (6U + HC_TASK_INPUT))
#define HC_OP_MONITOR (1U << (6U + HC_TASK_MONITOR))
#define HC_OP_RENDER (1U << (6U + HC_TASK_RENDER))

#define HC_STARTUP_RELEASE_BIT (1U << 12)
#define HC_STARTUP_ABORT_BIT (1U << 13)
#define HC_STARTUP_ACK_TIMEOUT_MS 1000U
#define HC_STARTUP_OPERATION_TIMEOUT_MS 5000U

static const char *const TAG = "HC_BOOT";
static EventGroupHandle_t s_startup_events;

bool hc_bootstrap_acknowledge_task(hc_task_id_t id)
{
    if (s_startup_events == NULL || id >= HC_TASK_COUNT) {
        return false;
    }
    if (xEventGroupSetBits(s_startup_events, (1U << id)) == 0) {
        return false;
    }
    return true;
}

bool hc_bootstrap_wait_terminal(bool *release_received)
{
    if (release_received == NULL || s_startup_events == NULL) {
        return false;
    }
    EventBits_t bits = xEventGroupWaitBits(
        s_startup_events,
        HC_STARTUP_RELEASE_BIT | HC_STARTUP_ABORT_BIT,
        pdFALSE,
        pdFALSE,
        portMAX_DELAY);
    if ((bits & HC_STARTUP_RELEASE_BIT) != 0 &&
        (bits & HC_STARTUP_ABORT_BIT) == 0) {
        *release_received = true;
        return true;
    }
    if ((bits & HC_STARTUP_ABORT_BIT) != 0 &&
        (bits & HC_STARTUP_RELEASE_BIT) == 0) {
        *release_received = false;
        return true;
    }
    return false;
}

bool hc_bootstrap_mark_operation(hc_task_id_t id)
{
    if (s_startup_events == NULL || id >= HC_TASK_COUNT) {
        return false;
    }
    if (!hc_tasks_mark_operational(id)) {
        return false;
    }
    xEventGroupSetBits(s_startup_events, (1U << (6U + id)));
    return true;
}

static TaskFunction_t task_entry(hc_task_id_t id)
{
    switch (id) {
    case HC_TASK_SAFETY: return hc_task_safety_entry;
    case HC_TASK_CONTROL: return hc_task_control_entry;
    case HC_TASK_TELEMETRY: return hc_task_telemetry_entry;
    case HC_TASK_INPUT: return hc_task_input_entry;
    case HC_TASK_MONITOR: return hc_task_monitor_entry;
    case HC_TASK_RENDER: return hc_task_render_entry;
    default: return NULL;
    }
}

static bool create_task(hc_task_id_t id)
{
    const hc_task_config_t *config = hc_tasks_get_config(id);
    TaskFunction_t entry = task_entry(id);
    if (config == NULL || entry == NULL) {
        return false;
    }

    TaskHandle_t handle = NULL;
    BaseType_t result = xTaskCreatePinnedToCore(
        entry,
        config->name,
        config->stack_bytes,
        NULL,
        config->priority,
        &handle,
        config->core);
    if (result != pdPASS || handle == NULL) {
        hc_tasks_mark_created(id, NULL);
        ESP_LOGE(TAG, "HC_TASK: %s creation FAILED", config->name);
        return false;
    }
    hc_tasks_mark_created(id, handle);
    ESP_LOGI(TAG, "HC_TASK: %s CREATED core=%u priority=%u stack=%u",
             config->name,
             (unsigned)config->core,
             (unsigned)config->priority,
             (unsigned)config->stack_bytes);
    return true;
}

static void abort_created_tasks(void)
{
    xEventGroupSetBits(s_startup_events, HC_STARTUP_ABORT_BIT);
    for (hc_task_id_t id = HC_TASK_SAFETY; id < HC_TASK_COUNT; id++) {
        hc_task_registry_entry_t entry;
        if (hc_tasks_get_entry(id, &entry) &&
            entry.creation_succeeded && entry.handle != NULL) {
            hc_tasks_mark_aborted(id);
            vTaskSuspend(entry.handle);
        }
    }
}

static void suspend_optional_monitor(void)
{
    hc_task_registry_entry_t monitor;
    if (hc_tasks_get_entry(HC_TASK_MONITOR, &monitor) &&
        monitor.creation_succeeded && monitor.handle != NULL) {
        hc_tasks_mark_optional_failed(HC_TASK_MONITOR);
        vTaskSuspend(monitor.handle);
    }
}

bool hc_bootstrap_start(bool gpio_inactive_commands_ok)
{
    ESP_LOGI(TAG, "M02.C FOUNDATION");

    if (!gpio_inactive_commands_ok) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: inactive GPIO initialization failed");
        return false;
    }

    if (!hc_tasks_init()) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: Task Registry resource FAILED");
        return false;
    }
    if (!hc_commands_init()) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: command FIFO FAILED");
        return false;
    }
    if (!hc_snapshots_init()) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: snapshot/mailbox resources FAILED");
        return false;
    }
    if (!hc_emergency_init()) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: emergency channel FAILED");
        return false;
    }

    s_startup_events = xEventGroupCreate();
    if (s_startup_events == NULL) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: startup event group FAILED");
        return false;
    }

    const hc_task_id_t mandatory_ids[] = {
        HC_TASK_SAFETY,
        HC_TASK_CONTROL,
        HC_TASK_TELEMETRY,
        HC_TASK_INPUT,
        HC_TASK_RENDER,
    };
    for (UBaseType_t i = 0; i < sizeof(mandatory_ids) / sizeof(mandatory_ids[0]); i++) {
        if (!create_task(mandatory_ids[i])) {
            abort_created_tasks();
            ESP_LOGE(TAG, "FOUNDATION startup FAILED");
            ESP_LOGW(TAG, "LED activation prohibited; STANDBY / FOUNDATION_FAILED");
            return false;
        }
    }

    bool monitor_created = false;
    if (HC_SYS_MONITOR_ENABLED != 0) {
        monitor_created = create_task(HC_TASK_MONITOR);
        if (!monitor_created) {
            hc_tasks_mark_optional_failed(HC_TASK_MONITOR);
            ESP_LOGW(TAG, "HC_TASK: HC_Monitor optional task creation FAILED");
        }
    } else {
        hc_tasks_mark_optional_failed(HC_TASK_MONITOR);
        ESP_LOGI(TAG, "HC_TASK: HC_Monitor omitted by configuration");
    }

    const EventBits_t mandatory_ack_mask =
        HC_ACK_SAFETY | HC_ACK_CONTROL | HC_ACK_TELEMETRY |
        HC_ACK_INPUT | HC_ACK_RENDER;
    EventBits_t desired_ack_mask = mandatory_ack_mask;
    if (monitor_created) {
        desired_ack_mask |= HC_ACK_MONITOR;
    }

    EventBits_t ack = xEventGroupWaitBits(
        s_startup_events,
        desired_ack_mask,
        pdFALSE,
        pdTRUE,
        pdMS_TO_TICKS(HC_STARTUP_ACK_TIMEOUT_MS));
    if ((ack & mandatory_ack_mask) != mandatory_ack_mask) {
        abort_created_tasks();
        ESP_LOGE(TAG, "FOUNDATION startup ACK timeout");
        ESP_LOGW(TAG, "LED activation prohibited; STANDBY / FOUNDATION_FAILED");
        return false;
    }

    if (monitor_created && (ack & HC_ACK_MONITOR) == 0) {
        suspend_optional_monitor();
        ESP_LOGW(TAG, "HC_TASK: HC_Monitor startup ACK timeout; optional task suspended");
    }

    xEventGroupSetBits(s_startup_events, HC_STARTUP_RELEASE_BIT);
    ESP_LOGI(TAG, "HC_BOOT: startup release granted");

    const EventBits_t mandatory_op_mask =
        HC_OP_SAFETY | HC_OP_CONTROL | HC_OP_TELEMETRY |
        HC_OP_INPUT | HC_OP_RENDER;
    EventBits_t operation = xEventGroupWaitBits(
        s_startup_events,
        mandatory_op_mask,
        pdFALSE,
        pdTRUE,
        pdMS_TO_TICKS(HC_STARTUP_OPERATION_TIMEOUT_MS));

    if ((operation & mandatory_op_mask) != mandatory_op_mask) {
        for (hc_task_id_t id = HC_TASK_SAFETY; id < HC_TASK_COUNT; id++) {
            if (id == HC_TASK_MONITOR) {
                continue;
            }
            hc_task_registry_entry_t entry;
            if (hc_tasks_get_entry(id, &entry) &&
                entry.creation_succeeded && !entry.operational &&
                entry.handle != NULL) {
                hc_tasks_mark_aborted(id);
                vTaskSuspend(entry.handle);
            }
        }
        ESP_LOGE(TAG, "FOUNDATION operation acknowledgement timeout");
        ESP_LOGW(TAG, "LED activation prohibited; STANDBY / FOUNDATION_FAILED");
        return false;
    }

    hc_system_snapshot_t system = {
        .timestamp_us = esp_timer_get_time(),
        .foundation_revision = 1,
        .led_activation_allowed = false,
        .gpio_inactive_commands_confirmed = true,
        .monitor_status = monitor_created ? HC_SUBSYSTEM_READY :
                                           HC_SUBSYSTEM_NOT_INITIALIZED,
        .foundation_status = HC_SUBSYSTEM_READY,
    };
    hc_snapshots_publish_system(&system);

    ESP_LOGI(TAG, "Foundation startup complete");
    ESP_LOGW(TAG, "Functional subsystems not implemented");
    ESP_LOGW(TAG, "LED activation prohibited");
    ESP_LOGI(TAG, "STANDBY / FOUNDATION_ONLY");
    return true;
}
