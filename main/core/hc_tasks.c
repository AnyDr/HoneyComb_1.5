#include "hc_tasks.h"

#include <stddef.h>

#include "esp_timer.h"
#include "esp_task_wdt.h"
#include "esp_err.h"
#include "task_config.h"
#include "system_monitor_config.h"
#include "hc_event_diagnostics.h"

static hc_task_registry_entry_t s_registry[HC_TASK_COUNT];
static portMUX_TYPE s_registry_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_initialized;
static hc_input_metrics_t s_input_metrics;
static hc_communication_metrics_t s_communication_metrics;
static hc_input_feedback_t s_feedback;
static uint32_t s_feedback_dropped;
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
static hc_event_diag_t s_events[HC_EVENT_DIAG_CAPACITY];
static unsigned s_event_read, s_event_count;
static uint32_t s_event_dropped;
#endif

static bool valid_id(hc_task_id_t id)
{
    return (unsigned)id < HC_TASK_COUNT;
}

static bool wdt_required(hc_task_id_t id)
{
    return id == HC_TASK_SAFETY || id == HC_TASK_CONTROL ||
           id == HC_TASK_TELEMETRY || id == HC_TASK_RENDER;
}

uint32_t hc_tasks_progress_timeout_us(hc_task_id_t id)
{
    switch (id) {
    case HC_TASK_SAFETY: return HC_SAFETY_PROGRESS_TIMEOUT_US;
    case HC_TASK_CONTROL: return HC_CONTROL_PROGRESS_TIMEOUT_US;
    case HC_TASK_TELEMETRY: return HC_TELEMETRY_PROGRESS_TIMEOUT_US;
    case HC_TASK_RENDER: return HC_RENDER_PROGRESS_TIMEOUT_US;
    case HC_TASK_INPUT: return HC_INPUT_PROGRESS_TIMEOUT_US;
    case HC_TASK_MONITOR: return HC_MONITOR_PROGRESS_TIMEOUT_US;
    case HC_TASK_COMMUNICATION: return HC_COMM_PROGRESS_TIMEOUT_US;
    default: return 0;
    }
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
        .progress = {.wdt_required = wdt_required(id)},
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
               HC_INPUT_TASK_PRIORITY, HC_INPUT_TASK_STACK_BYTES, true);
    init_entry(HC_TASK_MONITOR, HC_MONITOR_TASK_NAME, HC_MONITOR_TASK_CORE,
               HC_MONITOR_TASK_PRIORITY, HC_MONITOR_TASK_STACK_BYTES, true);
    init_entry(HC_TASK_RENDER, HC_RENDER_TASK_NAME, HC_RENDER_TASK_CORE,
               HC_RENDER_TASK_PRIORITY, HC_RENDER_TASK_STACK_BYTES, false);
    init_entry(HC_TASK_COMMUNICATION, HC_COMMUNICATION_TASK_NAME, HC_COMMUNICATION_TASK_CORE,
               HC_COMMUNICATION_TASK_PRIORITY, HC_COMMUNICATION_TASK_STACK_BYTES, true);
    portENTER_CRITICAL(&s_registry_lock);
    s_input_metrics = (hc_input_metrics_t){0};
    s_communication_metrics = (hc_communication_metrics_t){0};
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
    s_event_read = s_event_count = 0;
    s_event_dropped = 0;
#endif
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
        if (id == HC_TASK_MONITOR || id == HC_TASK_COMMUNICATION)
            entry->subsystem_status = HC_SUBSYSTEM_INITIALIZING;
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
    if ((id != HC_TASK_MONITOR && id != HC_TASK_INPUT && id != HC_TASK_COMMUNICATION) || (status != HC_SUBSYSTEM_DISABLED &&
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
    if (ok && !(entry->progress.wdt_attempted && entry->progress.wdt_error != ESP_OK))
        entry->subsystem_status = status;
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

bool hc_tasks_mark_input_status(hc_subsystem_status_t status)
{
    return mark_functional_status(HC_TASK_INPUT, status);
}

bool hc_tasks_publish_input_metrics(const hc_input_metrics_t *metrics)
{
    if (!metrics) return false;
    TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    portENTER_CRITICAL(&s_registry_lock);
    bool ok = s_initialized && owner && owner == s_registry[HC_TASK_INPUT].handle &&
              s_registry[HC_TASK_INPUT].operational;
    if (ok) s_input_metrics = *metrics;
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_get_input_metrics(hc_input_metrics_t *copy)
{
    if (!copy) return false;
    portENTER_CRITICAL(&s_registry_lock);
    bool ok = s_initialized && s_input_metrics.valid;
    if (ok) *copy = s_input_metrics;
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_publish_communication_metrics(const hc_communication_metrics_t *metrics)
{
    if (!metrics || !metrics->valid || metrics->timestamp_us < 0 ||
        (metrics->status != HC_SUBSYSTEM_NOT_INITIALIZED &&
         metrics->status != HC_SUBSYSTEM_READY && metrics->status != HC_SUBSYSTEM_FAILED))
        return false;
    TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    portENTER_CRITICAL(&s_registry_lock);
    hc_task_registry_entry_t *entry = &s_registry[HC_TASK_COMMUNICATION];
    const bool ok = s_initialized && owner && owner == entry->handle &&
        entry->operational && entry->startup_status == HC_STARTUP_OPERATIONAL &&
        (!s_communication_metrics.valid ||
         metrics->timestamp_us >= s_communication_metrics.timestamp_us);
    if (ok) {
        s_communication_metrics = *metrics;
        entry->subsystem_status = metrics->status;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

bool hc_tasks_get_communication_metrics(hc_communication_metrics_t *copy)
{
    if (!copy) return false;
    portENTER_CRITICAL(&s_registry_lock);
    const bool ok = s_initialized && s_communication_metrics.valid;
    if (ok) *copy = s_communication_metrics;
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
}

static unsigned feedback_priority(hc_feedback_event_t event)
{
    return event == HC_FEEDBACK_ACTIVE || event == HC_FEEDBACK_STANDBY ? 2U :
           event == HC_FEEDBACK_LIMIT ? 1U : 0U;
}

bool hc_tasks_publish_feedback(hc_feedback_event_t event, uint64_t epoch)
{
    if (event <= HC_FEEDBACK_NONE || event > HC_FEEDBACK_STANDBY) return false;
    const TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    TaskHandle_t input = NULL;
    portENTER_CRITICAL(&s_registry_lock);
    const bool authorized = s_initialized && owner &&
        owner == s_registry[HC_TASK_CONTROL].handle && s_registry[HC_TASK_CONTROL].operational;
    if (authorized) {
        if (s_registry[HC_TASK_INPUT].operational && s_registry[HC_TASK_INPUT].handle &&
            (s_feedback.event == HC_FEEDBACK_NONE || epoch != s_feedback.epoch ||
             feedback_priority(event) >= feedback_priority(s_feedback.event))) {
            if (s_feedback.event != HC_FEEDBACK_NONE && s_feedback_dropped != UINT32_MAX)
                ++s_feedback_dropped;
            s_feedback = (hc_input_feedback_t){.event = event, .epoch = epoch};
            input = s_registry[HC_TASK_INPUT].handle;
        } else if (s_feedback_dropped != UINT32_MAX) ++s_feedback_dropped;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    if (input) (void)xTaskNotifyIndexed(input, HC_NOTIFY_INDEX, HC_NOTIFY_INPUT_FEEDBACK, eSetBits);
    return input != NULL;
}

bool hc_tasks_take_feedback(hc_input_feedback_t *copy, uint32_t *dropped)
{
    if (!copy || !dropped) return false;
    const TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    portENTER_CRITICAL(&s_registry_lock);
    const bool ok = s_initialized && owner && owner == s_registry[HC_TASK_INPUT].handle &&
        s_registry[HC_TASK_INPUT].operational;
    if (ok) {
        *copy = s_feedback;
        *dropped = s_feedback_dropped;
        s_feedback.event = HC_FEEDBACK_NONE;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return ok;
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

/* Only the task itself may register/feed; registration failure is sticky. */
bool hc_tasks_progress_start(hc_task_id_t id)
{
    hc_task_registry_entry_t e;
    if (!hc_tasks_get_entry(id, &e) || !e.operational ||
        !e.handle || e.handle != xTaskGetCurrentTaskHandle()) return false;
    if (!e.progress.wdt_required) return true;
    if (e.progress.wdt_attempted)
        return e.progress.wdt_registered && e.progress.wdt_error == ESP_OK;

    esp_err_t err = esp_task_wdt_add(NULL);
    if (err == ESP_OK) err = esp_task_wdt_status(NULL);
    portENTER_CRITICAL(&s_registry_lock);
    s_registry[id].progress.wdt_attempted = true;
    s_registry[id].progress.wdt_registered = err == ESP_OK;
    s_registry[id].progress.wdt_error = err;
    if (err != ESP_OK) s_registry[id].subsystem_status = HC_SUBSYSTEM_FAILED;
    portEXIT_CRITICAL(&s_registry_lock);
    return err == ESP_OK;
}

bool hc_tasks_progress_complete(hc_task_id_t id)
{
    hc_task_registry_entry_t e;
    if (!hc_tasks_get_entry(id, &e) || !e.operational ||
        !e.handle || e.handle != xTaskGetCurrentTaskHandle()) return false;
    const int64_t now = esp_timer_get_time();
    if (now < e.operation_timestamp_us || (e.progress.valid && now < e.progress.timestamp_us))
        return false;
    esp_err_t err = e.progress.wdt_error;
    if (e.progress.wdt_required) {
        if (!e.progress.wdt_registered || err != ESP_OK) return false;
        err = esp_task_wdt_reset();
    }
    const uint64_t interval = (uint64_t)(now - (e.progress.valid ?
        e.progress.timestamp_us : e.operation_timestamp_us));
    const uint32_t duration = interval > UINT32_MAX ? UINT32_MAX : (uint32_t)interval;
    const uint32_t timeout = hc_tasks_progress_timeout_us(id);
    portENTER_CRITICAL(&s_registry_lock);
    hc_task_progress_t *p = &s_registry[id].progress;
    if (err == ESP_OK) {
        p->valid = true;
        p->timestamp_us = now;
        if (p->count != UINT32_MAX) ++p->count;
        if (duration > p->max_interval_us) p->max_interval_us = duration;
        if (duration >= timeout && p->late_intervals != UINT32_MAX) ++p->late_intervals;
    } else {
        p->wdt_error = err;
        s_registry[id].subsystem_status = HC_SUBSYSTEM_FAILED;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return err == ESP_OK;
}

bool hc_tasks_progress_failed(hc_task_id_t observer, hc_task_id_t target)
{
    hc_task_registry_entry_t o, t;
    if (!hc_tasks_get_entry(observer, &o) || !hc_tasks_get_entry(target, &t) ||
        !o.operational || o.handle != xTaskGetCurrentTaskHandle()) return true;
    if (t.optional && t.startup_status == HC_STARTUP_DISABLED) return false;
    if (terminal_failure(t.startup_status)) return true;
    if (t.progress.wdt_required && t.progress.late_intervals) return true;
    if (t.progress.wdt_attempted &&
        (!t.progress.wdt_registered || t.progress.wdt_error != ESP_OK)) return true;
    const int64_t now = esp_timer_get_time();
    const int64_t since = t.progress.valid ? t.progress.timestamp_us :
        t.operational ? t.operation_timestamp_us : o.operation_timestamp_us;
    return since < 0 || now < since ||
        now - since >= hc_tasks_progress_timeout_us(target);
}

bool hc_tasks_mandatory_progress_ready(void)
{
    /* Copy timestamps under the lock, sample now afterwards: Core 1 may
     * publish newer progress while Core 0 is evaluating readiness. */
    int64_t timestamps[HC_TASK_COUNT] = {0};
    portENTER_CRITICAL(&s_registry_lock);
    bool ready = s_initialized;
    for (unsigned i = 0; i < HC_TASK_COUNT && ready; ++i) {
        const hc_task_registry_entry_t *e = &s_registry[i];
        if (!e->progress.wdt_required) continue;
        const hc_task_progress_t *p = &e->progress;
        ready = e->operational && p->wdt_registered && p->wdt_error == ESP_OK &&
            p->valid && !p->late_intervals && e->subsystem_status != HC_SUBSYSTEM_FAILED;
        timestamps[i] = p->timestamp_us;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    const int64_t now = esp_timer_get_time();
    for (unsigned i = 0; i < HC_TASK_COUNT && ready; ++i) {
        if (!wdt_required((hc_task_id_t)i)) continue;
        ready = now >= timestamps[i] && timestamps[i] >= 0 &&
            now - timestamps[i] < hc_tasks_progress_timeout_us((hc_task_id_t)i);
    }
    return ready;
}

#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
bool hc_event_diag_push(const hc_event_diag_t *event)
{
    if (!event) return false;
    TaskHandle_t monitor = NULL;
    bool stored = false;
    portENTER_CRITICAL(&s_registry_lock);
    if (s_initialized) {
        const hc_task_registry_entry_t *m = &s_registry[HC_TASK_MONITOR];
        if (m->handle && !terminal_failure(m->startup_status)) {
            monitor = m->handle;
            if (s_event_count < HC_EVENT_DIAG_CAPACITY) {
                s_events[(s_event_read + s_event_count) % HC_EVENT_DIAG_CAPACITY] = *event;
                ++s_event_count;
                stored = true;
            } else if (s_event_dropped != UINT32_MAX) ++s_event_dropped;
        } else if (s_event_dropped != UINT32_MAX) ++s_event_dropped;
    }
    portEXIT_CRITICAL(&s_registry_lock);
    if (monitor) (void)xTaskNotifyIndexed(monitor, HC_NOTIFY_INDEX, HC_EVENT_DIAG_NOTIFY, eSetBits);
    return stored;
}

bool hc_event_diag_take(hc_event_diag_t *event, uint32_t *dropped)
{
    if (!event || !dropped) return false;
    const TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    bool taken = false;
    portENTER_CRITICAL(&s_registry_lock);
    if (s_initialized && owner && owner == s_registry[HC_TASK_MONITOR].handle) {
        *dropped = s_event_dropped;
        if (s_event_count) {
            *event = s_events[s_event_read];
            s_event_read = (s_event_read + 1U) % HC_EVENT_DIAG_CAPACITY;
            --s_event_count;
            taken = true;
        }
    }
    portEXIT_CRITICAL(&s_registry_lock);
    return taken;
}
#endif
