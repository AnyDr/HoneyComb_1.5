#include "hc_commands.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "resource_config.h"
#include "hc_tasks.h"

static QueueHandle_t s_command_queue;
static SemaphoreHandle_t s_stats_mutex;
static hc_command_stats_t s_stats;

bool hc_commands_init(void)
{
    s_stats_mutex = xSemaphoreCreateMutex();
    if (s_stats_mutex == NULL) {
        s_command_queue = NULL;
        return false;
    }
    s_command_queue = xQueueCreate(HC_COMMAND_FIFO_LENGTH, sizeof(hc_command_t));
    if (s_command_queue == NULL) {
        return false;
    }
    s_stats.accepted = 0;
    s_stats.rejection_busy = 0;
    s_stats.rejected_infrastructure = 0;
    s_stats.approximate_high_water = 0;
    return true;
}

hc_command_result_t hc_commands_submit(const hc_command_t *command)
{
    hc_task_registry_entry_t control;
    hc_command_t queued;

    if (command == NULL || s_command_queue == NULL || s_stats_mutex == NULL ||
        !hc_tasks_get_entry(HC_TASK_CONTROL, &control) ||
        !control.creation_succeeded || !control.operational ||
        control.handle == NULL) {
        if (s_stats_mutex != NULL &&
            xSemaphoreTake(s_stats_mutex, 0) == pdTRUE) {
            s_stats.rejected_infrastructure++;
            xSemaphoreGive(s_stats_mutex);
        }
        return HC_COMMAND_RESULT_REJECTED;
    }

    queued = *command;
    if (queued.timestamp_us == 0) {
        queued.timestamp_us = esp_timer_get_time();
    }

    if (xQueueSend(s_command_queue, &queued, 0) != pdPASS) {
        if (xSemaphoreTake(s_stats_mutex, 0) == pdTRUE) {
            s_stats.rejection_busy++;
            xSemaphoreGive(s_stats_mutex);
        }
        return HC_COMMAND_RESULT_BUSY;
    }

    if (xSemaphoreTake(s_stats_mutex, 0) == pdTRUE) {
        s_stats.accepted++;
        UBaseType_t occupancy = uxQueueMessagesWaiting(s_command_queue);
        if (occupancy > s_stats.approximate_high_water) {
            s_stats.approximate_high_water = occupancy;
        }
        xSemaphoreGive(s_stats_mutex);
    }

    xTaskNotify(control.handle, (1U << 0), eSetBits);
    return HC_COMMAND_RESULT_ACCEPTED;
}

bool hc_commands_receive(hc_command_t *command)
{
    if (command == NULL || s_command_queue == NULL) {
        return false;
    }
    return xQueueReceive(s_command_queue, command, 0) == pdPASS;
}

bool hc_commands_get_stats(hc_command_stats_t *copy)
{
    if (copy == NULL || s_stats_mutex == NULL) {
        return false;
    }
    if (xSemaphoreTake(s_stats_mutex, 0) != pdTRUE) {
        return false;
    }
    *copy = s_stats;
    xSemaphoreGive(s_stats_mutex);
    return true;
}
