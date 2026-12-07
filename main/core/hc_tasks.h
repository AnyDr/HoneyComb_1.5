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
} hc_task_registry_entry_t;

bool hc_tasks_init(void);
bool hc_tasks_get_entry(hc_task_id_t id, hc_task_registry_entry_t *copy);
bool hc_tasks_mark_created(hc_task_id_t id, TaskHandle_t handle);
bool hc_tasks_mark_entry_started(hc_task_id_t id);
bool hc_tasks_mark_operational(hc_task_id_t id);
bool hc_tasks_mark_aborted(hc_task_id_t id);
bool hc_tasks_mark_optional_failed(hc_task_id_t id);
TaskHandle_t hc_tasks_get_control_handle(void);
const hc_task_config_t *hc_tasks_get_config(hc_task_id_t id);

#endif
