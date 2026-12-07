#include "hc_task_entries.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "hc_bootstrap.h"
#include "hc_commands.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "hc_tasks.h"

#define HC_CONTROL_COMMAND_BIT (1U << 0)
#define HC_CONTROL_EMERGENCY_BIT (1U << 1)

static const char *const TAG = "HC_FOUNDATION";

static bool acknowledge_release(hc_task_id_t id)
{
    if (!hc_bootstrap_acknowledge_task(id)) {
        return false;
    }
    bool released = false;
    if (!hc_bootstrap_wait_terminal(&released)) {
        hc_tasks_mark_aborted(id);
        vTaskSuspend(NULL);
        return false;
    }
    if (!released) {
        hc_tasks_mark_aborted(id);
        vTaskSuspend(NULL);
        return false;
    }
    return hc_bootstrap_mark_operation(id);
}

void hc_task_safety_entry(void *parameters)
{
    hc_task_id_t id = HC_TASK_SAFETY;
    hc_tasks_mark_entry_started(id);
    if (!acknowledge_release(id)) {
        vTaskSuspend(NULL);
    }

    uint32_t notification = 0;
    for (;;) {
        xTaskNotifyWaitIndexed(0, UINT32_MAX, 0, &notification, portMAX_DELAY);
    }
}

void hc_task_control_entry(void *parameters)
{
    hc_task_id_t id = HC_TASK_CONTROL;
    hc_tasks_mark_entry_started(id);
    if (!acknowledge_release(id)) {
        vTaskSuspend(NULL);
    }

    uint32_t handled_emergency_generation = 0;
    uint32_t notification = 0;

    for (;;) {
        xTaskNotifyWaitIndexed(
            0,
            UINT32_MAX,
            0,
            &notification,
            portMAX_DELAY);

        hc_emergency_state_t emergency;
        if (hc_emergency_get(&emergency) &&
            emergency.latched &&
            emergency.generation != handled_emergency_generation) {
            handled_emergency_generation = emergency.generation;

            hc_safety_snapshot_t safety = {
                .timestamp_us = emergency.timestamp_us,
                .revision = emergency.generation,
                .emergency_latched = true,
                .reason = emergency.reason,
                .safety_status = HC_SUBSYSTEM_UNIMPLEMENTED,
            };
            hc_snapshots_publish_safety(&safety);
            ESP_LOGW(TAG, "Emergency latch observed by HC_Control generation=%lu",
                     (unsigned long)emergency.generation);
        }

        hc_command_t command;
        while (hc_commands_receive(&command)) {
            if (hc_emergency_get(&emergency) && emergency.latched) {
                continue;
            }
        }
    }
}

void hc_task_telemetry_entry(void *parameters)
{
    hc_task_id_t id = HC_TASK_TELEMETRY;
    hc_tasks_mark_entry_started(id);
    if (!acknowledge_release(id)) {
        vTaskSuspend(NULL);
    }
    uint32_t notification = 0;
    for (;;) {
        xTaskNotifyWaitIndexed(0, UINT32_MAX, 0, &notification, portMAX_DELAY);
    }
}

void hc_task_input_entry(void *parameters)
{
    hc_task_id_t id = HC_TASK_INPUT;
    hc_tasks_mark_entry_started(id);
    if (!acknowledge_release(id)) {
        vTaskSuspend(NULL);
    }
    uint32_t notification = 0;
    for (;;) {
        xTaskNotifyWaitIndexed(0, UINT32_MAX, 0, &notification, portMAX_DELAY);
    }
}

void hc_task_monitor_entry(void *parameters)
{
    hc_task_id_t id = HC_TASK_MONITOR;
    hc_tasks_mark_entry_started(id);
    if (!acknowledge_release(id)) {
        vTaskSuspend(NULL);
    }
    uint32_t notification = 0;
    for (;;) {
        xTaskNotifyWaitIndexed(0, UINT32_MAX, 0, &notification, portMAX_DELAY);
    }
}

void hc_task_render_entry(void *parameters)
{
    hc_task_id_t id = HC_TASK_RENDER;
    hc_tasks_mark_entry_started(id);
    if (!acknowledge_release(id)) {
        vTaskSuspend(NULL);
    }
    uint32_t notification = 0;
    for (;;) {
        xTaskNotifyWaitIndexed(0, UINT32_MAX, 0, &notification, portMAX_DELAY);
    }
}
