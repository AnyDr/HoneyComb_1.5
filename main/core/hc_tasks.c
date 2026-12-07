#include "hc_tasks.h"

#include "esp_timer.h"
#include "freertos/semphr.h"

#include "task_config.h"
#include "system_monitor_config.h"

static hc_task_registry_entry_t s_registry[HC_TASK_COUNT];
static SemaphoreHandle_t s_registry_mutex;

static void init_entry(hc_task_id_t id, const char *name, UBaseType_t core,
                       UBaseType_t priority, uint32_t stack_bytes, bool optional)
{
    hc_task_registry_entry_t *entry = &s_registry[id];
    entry->config.id = id;
    entry->config.name = name;
    entry->config.core = core;
    entry->config.priority = priority;
    entry->config.stack_bytes = stack_bytes;
    entry->handle = NULL;
    entry->creation_succeeded = false;
    entry->entry_acknowledged = false;
    entry->operational = false;
    entry->optional = optional;
    entry->startup_status = HC_STARTUP_IDLE;
    entry->entry_timestamp_us = 0;
    entry->operation_timestamp_us = 0;
}

bool hc_tasks_init(void)
{
    s_registry_mutex = xSemaphoreCreateMutex();
    if (s_registry_mutex == NULL) {
        return false;
    }

    init_entry(HC_TASK_SAFETY, HC_SAFETY_TASK_NAME, HC_SAFETY_TASK_CORE,
               HC_SAFETY_TASK_PRIORITY, HC_SAFETY_TASK_STACK_BYTES, false);
    init_entry(HC_TASK_CONTROL, HC_CONTROL_TASK_NAME, HC_CONTROL_TASK_CORE,
               HC_CONTROL_TASK_PRIORITY, HC_CONTROL_TASK_STACK_BYTES, false);
    init_entry(HC_TASK_TELEMETRY, HC_TELEMETRY_TASK_NAME, HC_TELEMETRY_TASK_CORE,
               HC_TELEMETRY_TASK_PRIORITY, HC_TELEMETRY_TASK_STACK_BYTES, false);
    init_entry(HC_TASK_INPUT, HC_INPUT_TASK_NAME, HC_INPUT_TASK_CORE,
               HC_INPUT_TASK_PRIORITY, HC_INPUT_TASK_STACK_BYTES, false);
    init_entry(HC_TASK_MONITOR, HC_MONITOR_TASK_NAME, HC_MONITOR_TASK_CORE,
               HC_MONITOR_TASK_PRIORITY, HC_MONITOR_TASK_STACK_BYTES,
               HC_SYS_MONITOR_ENABLED != 0);
    init_entry(HC_TASK_RENDER, HC_RENDER_TASK_NAME, HC_RENDER_TASK_CORE,
               HC_RENDER_TASK_PRIORITY, HC_RENDER_TASK_STACK_BYTES, false);
    return true;
}

bool hc_tasks_get_entry(hc_task_id_t id, hc_task_registry_entry_t *copy)
{
    if (id >= HC_TASK_COUNT || copy == NULL || s_registry_mutex == NULL) {
        return false;
    }
    if (xSemaphoreTake(s_registry_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    *copy = s_registry[id];
    xSemaphoreGive(s_registry_mutex);
    return true;
}

bool hc_tasks_mark_created(hc_task_id_t id, TaskHandle_t handle)
{
    if (id >= HC_TASK_COUNT || s_registry_mutex == NULL) {
        return false;
    }
    if (xSemaphoreTake(s_registry_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_registry[id].handle = handle;
    s_registry[id].creation_succeeded = (handle != NULL);
    s_registry[id].startup_status = (handle == NULL) ? HC_STARTUP_IDLE :
        (s_registry[id].entry_acknowledged ? HC_STARTUP_ACKNOWLEDGED : HC_STARTUP_CREATED);
    xSemaphoreGive(s_registry_mutex);
    return true;
}

bool hc_tasks_mark_entry_started(hc_task_id_t id)
{
    if (id >= HC_TASK_COUNT || s_registry_mutex == NULL) {
        return false;
    }
    if (xSemaphoreTake(s_registry_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_registry[id].entry_acknowledged = true;
    s_registry[id].entry_timestamp_us = esp_timer_get_time();
    s_registry[id].startup_status = HC_STARTUP_ACKNOWLEDGED;
    xSemaphoreGive(s_registry_mutex);
    return true;
}

bool hc_tasks_mark_operational(hc_task_id_t id)
{
    if (id >= HC_TASK_COUNT || s_registry_mutex == NULL) {
        return false;
    }
    if (xSemaphoreTake(s_registry_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_registry[id].operational = true;
    s_registry[id].operation_timestamp_us = esp_timer_get_time();
    s_registry[id].startup_status = HC_STARTUP_OPERATIONAL;
    xSemaphoreGive(s_registry_mutex);
    return true;
}

bool hc_tasks_mark_aborted(hc_task_id_t id)
{
    if (id >= HC_TASK_COUNT || s_registry_mutex == NULL) {
        return false;
    }
    if (xSemaphoreTake(s_registry_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_registry[id].startup_status = HC_STARTUP_ABORTED;
    s_registry[id].operational = false;
    xSemaphoreGive(s_registry_mutex);
    return true;
}

bool hc_tasks_mark_optional_failed(hc_task_id_t id)
{
    if (id >= HC_TASK_COUNT || s_registry_mutex == NULL) {
        return false;
    }
    if (xSemaphoreTake(s_registry_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_registry[id].operational = false;
    s_registry[id].startup_status = HC_STARTUP_OPTIONAL_FAILED;
    xSemaphoreGive(s_registry_mutex);
    return true;
}

TaskHandle_t hc_tasks_get_control_handle(void)
{
    TaskHandle_t handle = NULL;
    hc_task_registry_entry_t copy;
    if (hc_tasks_get_entry(HC_TASK_CONTROL, &copy) &&
        copy.creation_succeeded && copy.operational) {
        handle = copy.handle;
    }
    return handle;
}

const hc_task_config_t *hc_tasks_get_config(hc_task_id_t id)
{
    if (id >= HC_TASK_COUNT || s_registry_mutex == NULL) {
        return NULL;
    }
    return &s_registry[id].config;
}
