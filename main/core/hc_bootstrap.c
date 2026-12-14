#include "hc_bootstrap.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "hc_commands.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "hc_task_entries.h"
#include "hc_tasks.h"
#include "hc_system_monitor.h"
#include "resource_config.h"
#include "system_monitor_config.h"
#include "task_config.h"
#include "communication_config.h"

#define HC_ACK_BIT(id) (1U << (id))
#define HC_PREPARED_BIT(id) (1U << (7U + (id)))
#define HC_STARTUP_RELEASE_BIT (1U << 14)
#define HC_STARTUP_ABORT_BIT (1U << 15)
#define HC_STARTUP_PREPARE_BIT (1U << 16)
#define HC_MONITOR_PREPARE_BIT (1U << 17)
#define HC_MONITOR_RELEASE_BIT (1U << 18)
#define HC_STARTUP_RENDER_FAILED_BIT (1U << 19)
#define HC_INPUT_PREPARE_BIT (1U << 20)
#define HC_INPUT_RELEASE_BIT (1U << 21)
#define HC_COMM_PREPARE_BIT (1U << 22)
#define HC_COMM_RELEASE_BIT (1U << 23)
#define HC_STARTUP_ACK_TIMEOUT_MS 1000U
#define HC_STARTUP_PREPARE_TIMEOUT_MS 5000U

#define HC_ACK_MASK ((1U << HC_TASK_COUNT) - 1U)
#define HC_PREPARED_MASK (HC_ACK_MASK << 7U)
#define HC_STARTUP_FLAGS (HC_STARTUP_RELEASE_BIT | HC_STARTUP_ABORT_BIT | HC_STARTUP_PREPARE_BIT | \
    HC_MONITOR_PREPARE_BIT | HC_MONITOR_RELEASE_BIT | HC_STARTUP_RENDER_FAILED_BIT | \
    HC_INPUT_PREPARE_BIT | HC_INPUT_RELEASE_BIT | HC_COMM_PREPARE_BIT | HC_COMM_RELEASE_BIT)
_Static_assert(HC_TASK_SAFETY == 0 && HC_TASK_CONTROL == 1 && HC_TASK_TELEMETRY == 2 &&
               HC_TASK_INPUT == 3 && HC_TASK_MONITOR == 4 && HC_TASK_RENDER == 5 &&
               HC_TASK_COMMUNICATION == 6 && HC_TASK_COUNT == 7, "Task IDs/layout changed");
_Static_assert(sizeof(EventBits_t) == 4, "Startup requires 24 usable event bits");
_Static_assert((HC_ACK_MASK & HC_PREPARED_MASK) == 0 &&
               ((HC_ACK_MASK | HC_PREPARED_MASK) & HC_STARTUP_FLAGS) == 0 &&
               (HC_ACK_MASK | HC_PREPARED_MASK | HC_STARTUP_FLAGS) == 0x00ffffffU,
               "Startup event bits overlap or use reserved bits");

static const char *const TAG = "HC_BOOT";
static EventGroupHandle_t s_startup_events;

bool hc_bootstrap_acknowledge_task(hc_task_id_t id)
{
    if (s_startup_events == NULL || (unsigned)id >= HC_TASK_COUNT) {
        return false;
    }
    xEventGroupSetBits(s_startup_events, HC_ACK_BIT(id));
    return true;
}

bool hc_bootstrap_wait_prepare(hc_task_id_t id)
{
    if (s_startup_events == NULL || (unsigned)id >= HC_TASK_COUNT) {
        return false;
    }
    EventBits_t bits = xEventGroupWaitBits(s_startup_events,
        HC_STARTUP_PREPARE_BIT | HC_STARTUP_ABORT_BIT,
        pdFALSE, pdFALSE, portMAX_DELAY);
    return (bits & HC_STARTUP_PREPARE_BIT) != 0 &&
           (bits & HC_STARTUP_ABORT_BIT) == 0 &&
           (id != HC_TASK_MONITOR || (bits & HC_MONITOR_PREPARE_BIT) != 0) &&
           (id != HC_TASK_INPUT || (bits & HC_INPUT_PREPARE_BIT) != 0) &&
           (id != HC_TASK_COMMUNICATION || (bits & HC_COMM_PREPARE_BIT) != 0);
}

bool hc_bootstrap_mark_prepared(hc_task_id_t id)
{
    if (s_startup_events == NULL || !hc_tasks_mark_prepared(id)) {
        return false;
    }
    xEventGroupSetBits(s_startup_events, HC_PREPARED_BIT(id));
    return true;
}

void hc_bootstrap_report_render_prepare_failure(void)
{
    if (s_startup_events != NULL) {
        xEventGroupSetBits(s_startup_events, HC_STARTUP_RENDER_FAILED_BIT);
    }
}

static EventBits_t wait_terminal_bits(void)
{
    return xEventGroupWaitBits(s_startup_events,
        HC_STARTUP_RELEASE_BIT | HC_STARTUP_ABORT_BIT,
        pdFALSE, pdFALSE, portMAX_DELAY);
}

bool hc_bootstrap_wait_terminal(bool *release_received)
{
    if (release_received == NULL || s_startup_events == NULL) {
        return false;
    }
    EventBits_t bits = wait_terminal_bits();
    *release_received = (bits & HC_STARTUP_RELEASE_BIT) != 0 &&
                        (bits & HC_STARTUP_ABORT_BIT) == 0;
    return *release_received || (bits & HC_STARTUP_ABORT_BIT) != 0;
}

bool hc_bootstrap_wait_task_release(hc_task_id_t id)
{
    if (s_startup_events == NULL || (unsigned)id >= HC_TASK_COUNT) {
        return false;
    }
    EventBits_t bits = wait_terminal_bits();
    return (bits & HC_STARTUP_RELEASE_BIT) != 0 &&
           (bits & HC_STARTUP_ABORT_BIT) == 0 &&
           (id != HC_TASK_MONITOR || (bits & HC_MONITOR_RELEASE_BIT) != 0) &&
           (id != HC_TASK_INPUT || (bits & HC_INPUT_RELEASE_BIT) != 0) &&
           (id != HC_TASK_COMMUNICATION || (bits & HC_COMM_RELEASE_BIT) != 0);
}

bool hc_bootstrap_mark_operation(hc_task_id_t id)
{
    return hc_tasks_mark_operational(id);
}

static TaskFunction_t task_entry(hc_task_id_t id)
{
    switch (id) {
    case HC_TASK_SAFETY: return hc_task_safety_entry;
    case HC_TASK_CONTROL: return hc_task_control_entry;
    case HC_TASK_TELEMETRY: return hc_task_telemetry_entry;
    case HC_TASK_INPUT: return hc_task_input_entry;
    case HC_TASK_MONITOR: return hc_task_monitor_entry;
    case HC_TASK_RENDER: return hc_task_render_entry;
    case HC_TASK_COMMUNICATION: return hc_task_communication_entry;
    default: return NULL;
    }
}

static bool create_task(hc_task_id_t id)
{
    const hc_task_config_t *config = hc_tasks_get_config(id);
    TaskFunction_t entry = task_entry(id);
    if (config == NULL || entry == NULL) {
        return false;
    }
    TaskHandle_t handle = NULL;
    BaseType_t result = xTaskCreatePinnedToCore(entry, config->name,
        config->stack_bytes, NULL, config->priority, &handle, config->core);
    if (result != pdPASS || handle == NULL) {
        hc_tasks_mark_created(id, NULL);
        ESP_LOGE(TAG, "HC_TASK: %s creation FAILED", config->name);
        return false;
    }
    hc_tasks_mark_created(id, handle);
    ESP_LOGI(TAG, "HC_TASK: %s CREATED core=%u priority=%u stack=%u",
             config->name, (unsigned)config->core, (unsigned)config->priority,
             (unsigned)config->stack_bytes);
    return true;
}

static bool publish_startup_status(hc_subsystem_status_t foundation,
                                   hc_subsystem_status_t monitor)
{
    hc_system_snapshot_t system = {
        .timestamp_us = esp_timer_get_time(),
        .foundation_revision = 1,
        .led_activation_allowed = false,
        .gpio_inactive_commands_confirmed = true,
        .monitor_status = monitor,
        .foundation_status = foundation,
    };
    if (foundation == HC_SUBSYSTEM_READY) {
        hc_system_monitor_init_memory_after(&system);
    }
    return hc_snapshots_publish_system(&system);
}

static bool abort_created_tasks(const char *reason, hc_subsystem_status_t monitor)
{
    /* Only bootstrap decides RELEASE or ABORT, exactly once. No external
     * suspend/delete: tasks park themselves without holding any lock. */
    for (hc_task_id_t id = HC_TASK_SAFETY; id < HC_TASK_COUNT; id++) {
        hc_task_registry_entry_t entry;
        if (hc_tasks_get_entry(id, &entry) && entry.creation_succeeded) {
            hc_tasks_mark_aborted(id);
        }
    }
    if (monitor == HC_SUBSYSTEM_INITIALIZING || monitor == HC_SUBSYSTEM_UNIMPLEMENTED) {
        monitor = HC_SUBSYSTEM_NOT_INITIALIZED;
    }
    (void)publish_startup_status(HC_SUBSYSTEM_FAILED, monitor);
    xEventGroupSetBits(s_startup_events, HC_STARTUP_ABORT_BIT);
    ESP_LOGE(TAG, "FOUNDATION startup FAILED: %s", reason);
    ESP_LOGW(TAG, "LED activation prohibited; STANDBY / FOUNDATION_FAILED");
    return false;
}

bool hc_bootstrap_start(bool gpio_inactive_commands_ok)
{
    ESP_LOGI(TAG, "SYSTEM CONTROL / BOOT TX LOCKED");
    if (!gpio_inactive_commands_ok) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: inactive GPIO initialization failed");
        return false;
    }
    hc_system_monitor_init_memory_before();
    if (!hc_tasks_init()) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: Task Registry resource FAILED");
        return false;
    }
    if (!hc_commands_init()) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: command FIFO FAILED");
        return false;
    }
    if (!hc_snapshots_init()) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: snapshot/mailbox resources FAILED");
        return false;
    }
    if (!hc_emergency_init()) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: emergency channel FAILED");
        (void)publish_startup_status(HC_SUBSYSTEM_FAILED, HC_SUBSYSTEM_NOT_INITIALIZED);
        return false;
    }
    s_startup_events = xEventGroupCreate();
    if (s_startup_events == NULL) {
        ESP_LOGE(TAG, "FOUNDATION startup aborted: startup event group FAILED");
        (void)publish_startup_status(HC_SUBSYSTEM_FAILED, HC_SUBSYSTEM_NOT_INITIALIZED);
        return false;
    }

    const hc_task_id_t mandatory_ids[] = {
        HC_TASK_SAFETY, HC_TASK_CONTROL, HC_TASK_TELEMETRY,
        HC_TASK_RENDER,
    };
    hc_subsystem_status_t monitor_status = HC_SYS_MONITOR_ENABLED ?
        HC_SUBSYSTEM_NOT_INITIALIZED : HC_SUBSYSTEM_DISABLED;
    if (!HC_SYS_MONITOR_ENABLED) {
        hc_tasks_mark_optional_status(HC_TASK_MONITOR, HC_SUBSYSTEM_DISABLED);
    }
    EventBits_t mandatory_ack = 0;
    EventBits_t mandatory_prepared = 0;
    for (unsigned i = 0; i < sizeof(mandatory_ids) / sizeof(mandatory_ids[0]); ++i) {
        const hc_task_id_t id = mandatory_ids[i];
        if (!create_task(id)) {
            return abort_created_tasks("mandatory task creation", monitor_status);
        }
        mandatory_ack |= HC_ACK_BIT(id);
        mandatory_prepared |= HC_PREPARED_BIT(id);
    }

    bool input_allowed = create_task(HC_TASK_INPUT);
    if (!input_allowed) hc_tasks_mark_optional_failed(HC_TASK_INPUT);
    bool monitor_allowed = false;
    if (HC_SYS_MONITOR_ENABLED) {
        monitor_allowed = create_task(HC_TASK_MONITOR);
        if (!monitor_allowed) {
            hc_tasks_mark_optional_failed(HC_TASK_MONITOR);
            monitor_status = HC_SUBSYSTEM_FAILED;
            ESP_LOGW(TAG, "HC_TASK: HC_Monitor optional creation FAILED");
        } else {
            monitor_status = HC_SUBSYSTEM_INITIALIZING;
        }
    } else {
        ESP_LOGI(TAG, "HC_TASK: HC_Monitor omitted by configuration");
    }

    bool communication_allowed = false;
    if (HC_COMMUNICATION_ENABLED) {
        communication_allowed = create_task(HC_TASK_COMMUNICATION);
        if (!communication_allowed) hc_tasks_mark_optional_failed(HC_TASK_COMMUNICATION);
    } else {
        hc_tasks_mark_optional_status(HC_TASK_COMMUNICATION, HC_SUBSYSTEM_DISABLED);
        ESP_LOGI(TAG, "HC_TASK: HC_Communication omitted by configuration");
    }

    EventBits_t desired_ack = mandatory_ack |
        (communication_allowed ? HC_ACK_BIT(HC_TASK_COMMUNICATION) : 0U) |
        (monitor_allowed ? HC_ACK_BIT(HC_TASK_MONITOR) : 0U) |
        (input_allowed ? HC_ACK_BIT(HC_TASK_INPUT) : 0U);
    EventBits_t ack = xEventGroupWaitBits(s_startup_events, desired_ack,
        pdFALSE, pdTRUE, pdMS_TO_TICKS(HC_STARTUP_ACK_TIMEOUT_MS));
    if (monitor_allowed && (ack & HC_ACK_BIT(HC_TASK_MONITOR)) == 0) {
        monitor_allowed = false;
        monitor_status = HC_SUBSYSTEM_TIMEOUT;
        hc_tasks_mark_optional_status(HC_TASK_MONITOR, monitor_status);
        ESP_LOGW(TAG, "HC_TASK: HC_Monitor ACK timeout; excluded");
    }
    if (input_allowed && (ack & HC_ACK_BIT(HC_TASK_INPUT)) == 0) {
        input_allowed = false;
        hc_tasks_mark_optional_status(HC_TASK_INPUT, HC_SUBSYSTEM_TIMEOUT);
        ESP_LOGW(TAG, "HC_Input ACK timeout; excluded");
    }
    if (communication_allowed && (ack & HC_ACK_BIT(HC_TASK_COMMUNICATION)) == 0) {
        communication_allowed = false;
        hc_tasks_mark_optional_status(HC_TASK_COMMUNICATION, HC_SUBSYSTEM_TIMEOUT);
        ESP_LOGW(TAG, "HC_TASK: HC_Communication ACK timeout; excluded");
    }
    if ((ack & mandatory_ack) != mandatory_ack) {
        return abort_created_tasks("mandatory ACK timeout", monitor_status);
    }

    /* PREPARE is not RELEASE. All tasks remain behind the terminal gate. */
    xEventGroupSetBits(s_startup_events, HC_STARTUP_PREPARE_BIT |
        (monitor_allowed ? HC_MONITOR_PREPARE_BIT : 0U) |
        (input_allowed ? HC_INPUT_PREPARE_BIT : 0U) |
        (communication_allowed ? HC_COMM_PREPARE_BIT : 0U));
    EventBits_t desired_prepared = mandatory_prepared |
        (communication_allowed ? HC_PREPARED_BIT(HC_TASK_COMMUNICATION) : 0U) |
        (monitor_allowed ? HC_PREPARED_BIT(HC_TASK_MONITOR) : 0U) |
        (input_allowed ? HC_PREPARED_BIT(HC_TASK_INPUT) : 0U);
    EventBits_t prepared = xEventGroupWaitBits(s_startup_events, desired_prepared,
        pdFALSE, pdTRUE, pdMS_TO_TICKS(HC_STARTUP_PREPARE_TIMEOUT_MS));
    if (monitor_allowed && (prepared & HC_PREPARED_BIT(HC_TASK_MONITOR)) == 0) {
        monitor_allowed = false;
        monitor_status = HC_SUBSYSTEM_TIMEOUT;
        hc_tasks_mark_optional_status(HC_TASK_MONITOR, monitor_status);
        ESP_LOGW(TAG, "HC_TASK: HC_Monitor PREPARE timeout; excluded");
    }
    if (input_allowed && (prepared & HC_PREPARED_BIT(HC_TASK_INPUT)) == 0) {
        input_allowed = false;
        hc_tasks_mark_optional_status(HC_TASK_INPUT, HC_SUBSYSTEM_TIMEOUT);
        ESP_LOGW(TAG, "HC_Input PREPARE timeout; excluded");
    }
    if (communication_allowed && (prepared & HC_PREPARED_BIT(HC_TASK_COMMUNICATION)) == 0) {
        hc_tasks_mark_optional_status(HC_TASK_COMMUNICATION, HC_SUBSYSTEM_TIMEOUT);
        /* Radio PREPARE may still be inside a blocking SDK call. Excluding
         * its owner and releasing mandatory tasks would recreate the race.
         * ABORT keeps all outputs locked; the owner cleans up when it returns. */
        return abort_created_tasks("Communication PREPARE timeout / unsafe cleanup", monitor_status);
    }
    /* A failed Render never sets PREPARED. The existing bounded PREPARE wait
     * expires; retain the explicit failure cause instead of reporting only a timeout. */
    if ((prepared & HC_STARTUP_RENDER_FAILED_BIT) != 0) {
        return abort_created_tasks("Render SPI/DMA PREPARE failed", monitor_status);
    }
    if ((prepared & mandatory_prepared) != mandatory_prepared) {
        return abort_created_tasks("mandatory PREPARE timeout", monitor_status);
    }

    /* Bootstrap publishes the final startup decision before handing System
     * Snapshot ownership to the future Monitor. READY here means the barrier
     * passed, not functional readiness nor measured post-release execution. */
    if (!publish_startup_status(HC_SUBSYSTEM_READY, monitor_status)) {
        return abort_created_tasks("system snapshot publication", monitor_status);
    }
    xEventGroupSetBits(s_startup_events, HC_STARTUP_RELEASE_BIT |
        (monitor_allowed ? HC_MONITOR_RELEASE_BIT : 0U) |
        (input_allowed ? HC_INPUT_RELEASE_BIT : 0U) |
        (communication_allowed ? HC_COMM_RELEASE_BIT : 0U));
    ESP_LOGI(TAG, "Foundation startup barrier passed; RELEASE granted");
#if HC_DIAG_ACTIVE_PROFILE
    ESP_LOGW(TAG, "Isolated diagnostic profile; normal lamp power dispatch disabled");
#else
    ESP_LOGI(TAG, "System Control released; functional readiness and power state are owner-reported");
#endif
    return true;
}
