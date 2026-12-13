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
} hc_task_registry_entry_t;

bool hc_tasks_init(void);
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
bool hc_tasks_mark_optional_status(hc_task_id_t id, hc_subsystem_status_t status);
/* Task-context only. A notification target may exist before RELEASE. */
TaskHandle_t hc_tasks_get_notification_handle(hc_task_id_t id);
/* Ordinary commands require all mandatory foundation tasks operational. */
TaskHandle_t hc_tasks_get_control_handle(void);
void hc_tasks_record_render_revision(uint32_t revision);
const hc_task_config_t *hc_tasks_get_config(hc_task_id_t id);

#endif
