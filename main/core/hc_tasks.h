#ifndef HC_TASKS_H
#define HC_TASKS_H

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hc_types.h"

typedef struct {
    hc_task_id_t id;
    const char *name;
    UBaseType_t core;
    UBaseType_t priority;
    uint32_t stack_bytes;
} hc_task_config_t;

typedef struct {
    hc_task_config_t config;
    TaskHandle_t handle;
    bool creation_succeeded;
    bool entry_acknowledged;
    bool operational;
    bool optional;
    hc_startup_status_t startup_status;
    int64_t entry_timestamp_us;
    int64_t operation_timestamp_us;
    hc_subsystem_status_t subsystem_status;
    bool render_revision_valid;
    uint32_t render_revision;
    hc_task_progress_t progress;
} hc_task_registry_entry_t;

bool hc_tasks_init(void);
/* After RELEASE, owner registers once; after a completed service pass the
 * same owner records progress and feeds its own TWDT. No SDK call under lock. */
bool hc_tasks_progress_start(hc_task_id_t id);
bool hc_tasks_progress_complete(hc_task_id_t id);
uint32_t hc_tasks_progress_timeout_us(hc_task_id_t id);
/* Observer checks deadline relative to its own RELEASE when target has not
 * yet reported; registration failure is immediate, startup scheduling is not. */
bool hc_tasks_progress_failed(hc_task_id_t observer, hc_task_id_t target);
bool hc_tasks_mandatory_progress_ready(void);

bool hc_tasks_get_entry(hc_task_id_t id, hc_task_registry_entry_t *copy);
bool hc_tasks_mark_created(hc_task_id_t id, TaskHandle_t handle);
bool hc_tasks_mark_entry_started(hc_task_id_t id);
bool hc_tasks_mark_prepared(hc_task_id_t id);
bool hc_tasks_mark_operational(hc_task_id_t id);
bool hc_tasks_mark_aborted(hc_task_id_t id);
bool hc_tasks_mark_optional_failed(hc_task_id_t id);
/* Monitor only, after the first successful diagnostic publication. */
bool hc_tasks_mark_monitor_ready(void);
/* HC_Safety only; functional state, separate from RELEASE/OPERATIONAL. */
bool hc_tasks_mark_safety_status(hc_subsystem_status_t status);
/* HC_Control only, separate from RELEASE/OPERATIONAL. */
bool hc_tasks_mark_control_status(hc_subsystem_status_t status);
bool hc_tasks_mark_input_status(hc_subsystem_status_t status);
bool hc_tasks_publish_input_metrics(const hc_input_metrics_t *metrics);
bool hc_tasks_get_input_metrics(hc_input_metrics_t *copy);
/* Communication owner only publishes; readers receive an independent copy. */
bool hc_tasks_publish_communication_metrics(const hc_communication_metrics_t *metrics);
bool hc_tasks_get_communication_metrics(hc_communication_metrics_t *copy);
/* One bounded best-effort value mailbox, Control producer / Input consumer.
 * Higher-priority power cues supersede pending ordinary cues. Never blocks. */
bool hc_tasks_publish_feedback(hc_feedback_event_t event, uint64_t epoch);
bool hc_tasks_take_feedback(hc_input_feedback_t *copy, uint32_t *dropped);
bool hc_tasks_mark_optional_status(hc_task_id_t id, hc_subsystem_status_t status);
/* Task-context only. A notification target may exist before RELEASE. */
TaskHandle_t hc_tasks_get_notification_handle(hc_task_id_t id);
/* Ordinary commands require all mandatory foundation tasks operational. */
TaskHandle_t hc_tasks_get_control_handle(void);
void hc_tasks_record_render_revision(uint32_t revision);
const hc_task_config_t *hc_tasks_get_config(hc_task_id_t id);

#endif
