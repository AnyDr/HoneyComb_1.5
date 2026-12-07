#include "hc_commands.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "resource_config.h"
#include "hc_tasks.h"

static QueueHandle_t s_command_queue;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static hc_command_stats_t s_stats;

bool hc_commands_init(void)
{
    /* Bootstrap only. No producers exist until the foundation is released. */
    portENTER_CRITICAL(&s_stats_lock);
    s_stats = (hc_command_stats_t){0};
    portEXIT_CRITICAL(&s_stats_lock);
    s_command_queue = xQueueCreate(HC_COMMAND_FIFO_LENGTH, sizeof(hc_command_t));
    return s_command_queue != NULL;
}

hc_command_result_t hc_commands_submit(const hc_command_t *command)
{
    TaskHandle_t control = hc_tasks_get_control_handle();
    if (command == NULL || control == NULL || s_command_queue == NULL) {
        portENTER_CRITICAL(&s_stats_lock);
        s_stats.rejected_infrastructure++;
        portEXIT_CRITICAL(&s_stats_lock);
        return HC_COMMAND_RESULT_REJECTED;
    }

    hc_command_t queued = *command;
    if (queued.timestamp_us == 0) {
        queued.timestamp_us = esp_timer_get_time();
    }

    if (xQueueSend(s_command_queue, &queued, 0) != pdPASS) {
        portENTER_CRITICAL(&s_stats_lock);
        s_stats.rejection_busy++;
        /* A failed send with zero wait implies the queue was full. */
        s_stats.approximate_high_water = HC_COMMAND_FIFO_LENGTH;
        portEXIT_CRITICAL(&s_stats_lock);
        return HC_COMMAND_RESULT_BUSY;
    }

    /* Sample outside the critical section: no RTOS API under app spinlocks.
     * A consumer can run before this sample, so high-water is approximate. */
    const UBaseType_t occupancy = uxQueueMessagesWaiting(s_command_queue);
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.accepted++;
    if (occupancy > s_stats.approximate_high_water) {
        s_stats.approximate_high_water = occupancy;
    }
    portEXIT_CRITICAL(&s_stats_lock);

    xTaskNotifyIndexed(control, HC_NOTIFY_INDEX, HC_NOTIFY_CONTROL_COMMAND, eSetBits);
    return HC_COMMAND_RESULT_ACCEPTED;
}

bool hc_commands_receive(hc_command_t *command)
{
    if (command == NULL || s_command_queue == NULL) {
        return false;
    }
    return xQueueReceive(s_command_queue, command, 0) == pdPASS;
}

bool hc_commands_record_completion(const hc_command_t *command,
                                   hc_command_result_t result)
{
    if (command == NULL || (result != HC_COMMAND_RESULT_UNSUPPORTED &&
                            result != HC_COMMAND_RESULT_SAFETY_BLOCKED)) {
        return false;
    }
    const hc_command_completion_t completion = {
        .valid = true,
        .source = command->source,
        .identifier = command->identifier,
        .operation = command->operation,
        .result = result,
        .timestamp_us = esp_timer_get_time(),
    };
    portENTER_CRITICAL(&s_stats_lock);
    if (result == HC_COMMAND_RESULT_SAFETY_BLOCKED) {
        s_stats.completed_safety_blocked++;
    } else {
        s_stats.completed_unsupported++;
    }
    s_stats.last_completion = completion;
    portEXIT_CRITICAL(&s_stats_lock);
    return true;
}

bool hc_commands_get_stats(hc_command_stats_t *copy)
{
    if (copy == NULL || s_command_queue == NULL) {
        return false;
    }
    /* Counters are coherent; occupancy is a separately sampled queue value.
     * All counters are uint32_t modulo counters, not an unbounded history. */
    portENTER_CRITICAL(&s_stats_lock);
    *copy = s_stats;
    portEXIT_CRITICAL(&s_stats_lock);
    copy->occupancy = uxQueueMessagesWaiting(s_command_queue);
    return true;
}
