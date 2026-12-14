#include "hc_commands.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "resource_config.h"
#include "hc_tasks.h"
#include "hc_snapshots.h"
#include "hc_emergency.h"
#include "hc_control_policy.h"
#include "hc_event_diagnostics.h"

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

static hc_command_result_t reject(const hc_command_t *command, hc_command_result_t result)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.admission_rejected[result];
    if (result == HC_COMMAND_RESULT_BUSY) ++s_stats.rejection_busy;
    else ++s_stats.rejected_infrastructure;
    portEXIT_CRITICAL(&s_stats_lock);
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
    hc_event_diag_command(HC_EVENT_ADMISSION, command, result, esp_timer_get_time());
#else
    (void)command;
#endif
    return result;
}

hc_command_result_t hc_commands_submit(const hc_command_t *command)
{
    if (!hc_command_valid(command))
        return reject(command, HC_COMMAND_RESULT_INVALID_ARGUMENT);

    const int64_t now = esp_timer_get_time();
    TaskHandle_t control = hc_tasks_get_control_handle();
    if (now < 0 || !control || !s_command_queue)
        return reject(command, HC_COMMAND_RESULT_NOT_READY);

    const bool network = command->source == HC_COMMAND_SOURCE_ESPNOW;
    hc_emergency_state_t emergency;
    /* Local producers have observed an epoch before decoding the action.
     * Never restamp a pre-trip gesture/frame as a new manual request. POWER_OFF
     * is fail-safe but still obeys ordinary epoch/queue policy. */
    if (!network) {
        if (!hc_emergency_get(&emergency))
            return reject(command, HC_COMMAND_RESULT_NOT_READY);
        if (command->emergency_generation != emergency.generation ||
            command->admission_epoch != emergency.admission_epoch ||
            command->timestamp_us < 0 || command->timestamp_us > now ||
            (emergency.generation != 0 && command->timestamp_us <= emergency.timestamp_us))
            return reject(command, HC_COMMAND_RESULT_SAFETY_BLOCKED);
        /* Long press begins 1500 ms before submission; TTL starts at receipt,
         * not at the start of the physical gesture. */
        if (emergency.latched && command->operation != HC_COMMAND_OP_POWER_OFF &&
            (!hc_command_manual_recovery(command) || now <= emergency.timestamp_us))
            return reject(command, HC_COMMAND_RESULT_SAFETY_BLOCKED);
    }

    if (!hc_tasks_mandatory_progress_ready())
        return reject(command, HC_COMMAND_RESULT_NOT_READY);

    hc_control_state_t state;
    if (!hc_snapshots_get_control(&state))
        return reject(command, HC_COMMAND_RESULT_BUSY);
    if (!state.valid || !state.settings_valid ||
        (state.control_status != HC_SUBSYSTEM_READY && state.control_status != HC_SUBSYSTEM_DEGRADED))
        return reject(command, HC_COMMAND_RESULT_NOT_READY);

    /* Admission epoch is sampled before enqueue. A trip between this copy and
     * enqueue cannot authorize execution: Control rechecks the generation and
     * latch. No RTOS queue operation inside the emergency spinlock. */
    hc_command_t queued = *command;
    if (network) {
        const hc_command_result_t admission = hc_network_command_admission(&queued);
        if (admission != HC_COMMAND_RESULT_ACCEPTED)
            return reject(command, admission);
    } else {
        queued.timestamp_us = now;
        queued.emergency_generation = emergency.generation;
        queued.admission_epoch = emergency.admission_epoch;
    }
    if (xQueueSend(s_command_queue, &queued, 0) != pdPASS) {
        portENTER_CRITICAL(&s_stats_lock);
        s_stats.approximate_high_water = HC_COMMAND_FIFO_LENGTH;
        portEXIT_CRITICAL(&s_stats_lock);
        return reject(command, HC_COMMAND_RESULT_BUSY);
    }

    /* Approximate occupancy; a consumer may run before this sample. */
    const UBaseType_t occupancy = uxQueueMessagesWaiting(s_command_queue);
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.accepted;
    if (occupancy > s_stats.approximate_high_water)
        s_stats.approximate_high_water = occupancy;
    portEXIT_CRITICAL(&s_stats_lock);

#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
    hc_event_diag_command(HC_EVENT_ADMISSION, &queued, HC_COMMAND_RESULT_ACCEPTED, queued.timestamp_us);
#endif
    xTaskNotifyIndexed(control, HC_NOTIFY_INDEX, HC_NOTIFY_CONTROL_COMMAND, eSetBits);
    return HC_COMMAND_RESULT_ACCEPTED;
}

static bool control_owner(void)
{
    const TaskHandle_t owner = hc_tasks_get_notification_handle(HC_TASK_CONTROL);
    return owner && xTaskGetCurrentTaskHandle() == owner;
}

bool hc_commands_receive(hc_command_t *command)
{
    return command && s_command_queue && control_owner() &&
        xQueueReceive(s_command_queue, command, 0) == pdPASS;
}

bool hc_commands_record_completion(const hc_command_t *command,
                                   hc_command_result_t result)
{
    if (!command || !control_owner() || result <= HC_COMMAND_RESULT_ACCEPTED ||
        result >= HC_COMMAND_RESULT_COUNT || result == HC_COMMAND_RESULT_REJECTED)
        return false;
    const hc_command_completion_t completion = {
        .valid = true, .source = command->source, .identifier = command->identifier,
        .device_id = command->device_id, .session_id = command->session_id,
        .operation = command->operation, .result = result,
        .timestamp_us = esp_timer_get_time(),
    };
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.completions[result];
    if (result == HC_COMMAND_RESULT_SAFETY_BLOCKED) ++s_stats.completed_safety_blocked;
    if (result == HC_COMMAND_RESULT_UNSUPPORTED) ++s_stats.completed_unsupported;
    s_stats.last_completion = completion;
    portEXIT_CRITICAL(&s_stats_lock);
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
    hc_event_diag_command(HC_EVENT_COMPLETION, command, result, completion.timestamp_us);
#endif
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
