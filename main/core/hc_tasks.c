#include "hc_tasks.h"

#include "esp_timer.h"
#include "task_config.h"
#include "system_monitor_config.h"

static hc_task_registry_entry_t s_registry[HC_TASK_COUNT];
static portMUX_TYPE s_registry_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_initialized;

static bool valid_id(hc_task_id_t id)
{
    return (unsigned)id < HC_TASK_COUNT;
}

static bool terminal_failure(hc_startup_status_t status)
{
    return status == HC_STARTUP_ABORTED || status == HC_STARTUP_OPTIONAL_FAILED ||
           status == HC_STARTUP_DISABLED || status == HC_STARTUP_TIMEOUT ||
           status == HC_STARTUP_CREATION_FAILED;
}

static void init_entry(hc_task_id_t id, const char *name, UBaseType_t core,
                       UBaseType_t priority, uint32_t stack_bytes, bool optional)
{
    s_registry[id] = (hc_task_registry_entry_t){
        .config = { .id = id, .name = name, .core = core,
                    .priority = priority, .stack_bytes = stack_bytes },
        .optional = optional,
        .startup_status = HC_STARTUP_IDLE,
        .subsystem_status = HC_SUBSYSTEM_UNIMPLEMENTED,
    };
}

bool hc_tasks_init(void)
{
    /* Bootstrap only, before any application task is created. */
    init_entry(HC_TASK_SAFETY, HC_SAFETY_TASK_NAME, HC_SAFETY_TASK_CORE,
               HC_SAFETY_TASK_PRIORITY, HC_SAFETY_TASK_STACK_BYTES, false);
    init_entry(HC_TASK_CONTROL, HC_CONTROL_TASK_NAME, HC_CONTROL_TASK_CORE,
               HC_CONTROL_TASK_PRIORITY, HC_CONTROL_TASK_STACK_BYTES, false);
    init_entry(HC_TASK_TELEMETRY, HC_TELEMETRY_TASK_NAME, HC_TELEMETRY_TASK_CORE,
               HC_TELEMETRY_TASK_PRIORITY, HC_TELEMETRY_TASK_STACK_BYTES, false);
    init_entry(HC_TASK_INPUT, HC_INPUT_TASK_NAME, HC_INPUT_TASK_CORE,
               HC_INPUT_TASK_PRIORITY, HC_INPUT_TASK_STACK_BYTES, false);
    init_entry(HC_TASK_MONITOR, HC_MONITOR_TASK_NAME, HC_MONITOR_TASK_CORE,
               HC_MONITOR_TASK_PRIORITY, HC_MONITOR_TASK_STACK_BYTES, true);
    init_entry(HC_TASK_RENDER, HC_RENDER_TASK_NAME, HC_RENDER_TASK_CORE,
               HC_RENDER_TASK_PRIORITY, HC_RENDER_TASK_STACK_BYTES, false);
    portENTER_CRITICAL(&s_registry_lock);
    s_initialized = true;
    portEXIT_CRITICAL(&s_registry_lock);
    return true;
}

bool hc_tasks_get_entry(hc_task_id_t id, hc_task_registry_entry_t *copy)
{
    if (!valid_id(id) || copy == NULL) {
        return false;
    }
    portENTER_CRITICAL(&s_registry_lock);
    bool ok = s_initialized;
    if (ok) {
        *copy = s_registry[id];
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_mark_created(hc_task_id_t id, TaskHandle_t handle)
{
    if (!valid_id(id)) {
        return false;
    }
    portENTER_CRITICAL(&s_registry_lock);
    bool ok = s_initialized;
    if (ok) {
        hc_task_registry_entry_t *entry = &s_registry[id];
        entry->handle = handle;
        entry->creation_succeeded = (handle != NULL);
        if (!terminal_failure(entry->startup_status)) {
            if (handle == NULL) {
                entry->startup_status = HC_STARTUP_CREATION_FAILED;
                entry->subsystem_status = HC_SUBSYSTEM_FAILED;
            } else if (!entry->entry_acknowledged) {
                entry->startup_status = HC_STARTUP_CREATED;
            }
        }
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_mark_entry_started(hc_task_id_t id)
{
    if (!valid_id(id)) {
        return false;
    }
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_registry_lock);
    hc_task_registry_entry_t *entry = &s_registry[id];
    bool ok = s_initialized && !terminal_failure(entry->startup_status);
    if (ok) {
        entry->entry_acknowledged = true;
        entry->entry_timestamp_us = now;
        entry->startup_status = HC_STARTUP_ACKNOWLEDGED;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_mark_prepared(hc_task_id_t id)
{
    if (!valid_id(id)) {
        return false;
    }
    portENTER_CRITICAL(&s_registry_lock);
    hc_task_registry_entry_t *entry = &s_registry[id];
    bool ok = s_initialized && entry->creation_succeeded &&
              entry->startup_status == HC_STARTUP_ACKNOWLEDGED;
    if (ok) {
        entry->startup_status = HC_STARTUP_PREPARED;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_mark_operational(hc_task_id_t id)
{
    if (!valid_id(id)) {
        return false;
    }
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_registry_lock);
    hc_task_registry_entry_t *entry = &s_registry[id];
    bool ok = s_initialized && entry->startup_status == HC_STARTUP_PREPARED;
    if (ok) {
        entry->operational = true;
        entry->operation_timestamp_us = now;
        entry->startup_status = HC_STARTUP_OPERATIONAL;
        /* Task operational status is not functional readiness. Telemetry
         * has sensor acquisition only; its own snapshot describes channel readiness. */
        if (id == HC_TASK_MONITOR) entry->subsystem_status = HC_SUBSYSTEM_INITIALIZING;
        if (id == HC_TASK_TELEMETRY) entry->subsystem_status = HC_SUBSYSTEM_DEGRADED;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_mark_aborted(hc_task_id_t id)
{
    if (!valid_id(id)) {
        return false;
    }
    portENTER_CRITICAL(&s_registry_lock);
    bool ok = s_initialized;
    if (ok && !terminal_failure(s_registry[id].startup_status)) {
        s_registry[id].startup_status = HC_STARTUP_ABORTED;
        s_registry[id].operational = false;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_mark_optional_status(hc_task_id_t id, hc_subsystem_status_t status)
{
    if (id != HC_TASK_MONITOR || (status != HC_SUBSYSTEM_DISABLED &&
        status != HC_SUBSYSTEM_TIMEOUT && status != HC_SUBSYSTEM_FAILED)) {
        return false;
    }
    portENTER_CRITICAL(&s_registry_lock);
    bool ok = s_initialized;
    if (ok) {
        s_registry[id].operational = false;
        s_registry[id].startup_status = status == HC_SUBSYSTEM_DISABLED ?
            HC_STARTUP_DISABLED : (status == HC_SUBSYSTEM_TIMEOUT ?
            HC_STARTUP_TIMEOUT : HC_STARTUP_OPTIONAL_FAILED);
        s_registry[id].subsystem_status = status;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_mark_monitor_ready(void)
{
    portENTER_CRITICAL(&s_registry_lock);
    hc_task_registry_entry_t *entry = &s_registry[HC_TASK_MONITOR];
    const bool ok = s_initialized && entry->operational &&
                    entry->startup_status == HC_STARTUP_OPERATIONAL;
    if (ok) {
        entry->subsystem_status = HC_SUBSYSTEM_READY;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

static bool mark_functional_status(hc_task_id_t id, hc_subsystem_status_t status)
{
    if (status != HC_SUBSYSTEM_READY && status != HC_SUBSYSTEM_DEGRADED &&
        status != HC_SUBSYSTEM_FAILED) return false;
    const TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    portENTER_CRITICAL(&s_registry_lock);
    hc_task_registry_entry_t *entry = &s_registry[id];
    const bool ok = s_initialized && owner != NULL && owner == entry->handle &&
        entry->operational && entry->startup_status == HC_STARTUP_OPERATIONAL;
    if (ok) entry->subsystem_status = status;
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_mark_safety_status(hc_subsystem_status_t status)
{
    return mark_functional_status(HC_TASK_SAFETY, status);
}

bool hc_tasks_mark_control_status(hc_subsystem_status_t status)
{
    return mark_functional_status(HC_TASK_CONTROL, status);
}

bool hc_tasks_mark_optional_failed(hc_task_id_t id)
{
    return hc_tasks_mark_optional_status(id, HC_SUBSYSTEM_FAILED);
}

TaskHandle_t hc_tasks_get_notification_handle(hc_task_id_t id)
{
    hc_task_registry_entry_t entry;
    if (hc_tasks_get_entry(id, &entry) && entry.creation_succeeded &&
        !terminal_failure(entry.startup_status)) {
        return entry.handle;
    }
    return NULL;
}

TaskHandle_t hc_tasks_get_control_handle(void)
{
    /* No sleeping mutex, queue operation, logging or SDK call under this lock. */
    TaskHandle_t handle = NULL;
    portENTER_CRITICAL(&s_registry_lock);
    bool ready = s_initialized;
    for (unsigned i = 0; i < HC_TASK_COUNT && ready; ++i) {
        if (!s_registry[i].optional && !s_registry[i].operational) {
            ready = false;
        }
    }
    if (ready) {
        handle = s_registry[HC_TASK_CONTROL].handle;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return handle;
}

void hc_tasks_record_render_revision(uint32_t revision)
{
    /* HC_Render is the sole writer after initialization. */
    portENTER_CRITICAL(&s_registry_lock);
    if (s_initialized && s_registry[HC_TASK_RENDER].operational) {
        s_registry[HC_TASK_RENDER].render_revision = revision;
        s_registry[HC_TASK_RENDER].render_revision_valid = true;
    }
    portEXIT_CRITICAL(&s_registry_lock);
}

const hc_task_config_t *hc_tasks_get_config(hc_task_id_t id)
{
    if (!valid_id(id)) {
        return NULL;
    }
    portENTER_CRITICAL(&s_registry_lock);
    bool ok = s_initialized;
    portEXIT_CRITICAL(&s_registry_lock);
    /* Configuration is immutable after initialization. */
    return ok ? &s_registry[id].config : NULL;
}
