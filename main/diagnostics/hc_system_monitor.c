#include "hc_system_monitor.h"
#include "system_monitor_config.h"

#if HC_SYS_MONITOR_ENABLED
#include <inttypes.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/idf_additions.h"
#include "hc_commands.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "hc_tasks.h"
#include "hc_event_diagnostics.h"
#if HC_DIAG_ENCODER_COMMANDS_ENABLED
#include "animation_registry.h"
#include "hc_encoder.h"
#endif
#include "resource_config.h"
#include "hc_render_schedule.h"
#include "current_sensor_config.h"
#include "temperature_sensor_config.h"
#include "hc_telemetry_policy.h"
#include "energy_config.h"

_Static_assert(sizeof(configRUN_TIME_COUNTER_TYPE) == 8U, "Monitor needs 64-bit runtime counters");
_Static_assert(sizeof(StackType_t) == 1U, "Stack HWM units must be bytes on ESP32");
_Static_assert(configNUMBER_OF_CORES == 2, "Monitor expects two cores");
#if !CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER || !configGENERATE_RUN_TIME_STATS || !configUSE_TRACE_FACILITY
#error "Monitor needs ESP_TIMER runtime statistics and trace facility"
#endif

static const char *const TAG = "HC_MON";
#define HC_INTERNAL_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#define HC_DMA_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT)
#define HC_PERIOD_US ((uint64_t)HC_SYS_MONITOR_PERIOD_MS * 1000U)
#define HC_TICK_US (1000000U / configTICK_RATE_HZ)

/* Bounded storage; not placed on the Monitor stack. Only HC_Monitor accesses
 * the working copy after RELEASE. The synchronized System Snapshot is public. */
static hc_system_snapshot_t s_work; /* init_memory used by bootstrap before RELEASE */
static struct {
    bool valid;
    uint64_t time_us;
    uint64_t idle_us;
} s_cpu_previous[2];
static hc_stack_status_t s_stack_previous[HC_TASK_COUNT];
static struct {
    bool valid;
    uint64_t completed, timestamp_us;
} s_render_previous;

static void collect_heap(hc_monitor_heap_t *out, uint32_t caps)
{
    multi_heap_info_t info;
    heap_caps_get_info(&info, caps);
    *out = (hc_monitor_heap_t){
        .total_bytes = (uint32_t)heap_caps_get_total_size(caps),
        .free_bytes = (uint32_t)info.total_free_bytes,
        .minimum_free_bytes = (uint32_t)info.minimum_free_bytes,
        .largest_free_block = (uint32_t)info.largest_free_block,
        .allocated_blocks = (uint32_t)info.allocated_blocks,
        .free_blocks = (uint32_t)info.free_blocks,
    };
}

void hc_system_monitor_init_memory_before(void)
{
#if HC_SYS_MONITOR_INIT_MEMORY
    collect_heap(&s_work.init_memory.internal_before, HC_INTERNAL_CAPS);
    collect_heap(&s_work.init_memory.dma_before, HC_DMA_CAPS);
#endif
}

void hc_system_monitor_init_memory_after(hc_system_snapshot_t *system)
{
#if HC_SYS_MONITOR_INIT_MEMORY
    if (system == NULL) return;
    collect_heap(&s_work.init_memory.internal_after, HC_INTERNAL_CAPS);
    collect_heap(&s_work.init_memory.dma_after, HC_DMA_CAPS);
    s_work.init_memory.valid = true;
    system->init_memory = s_work.init_memory;
    ESP_LOGI(TAG, "INIT internal free before=%" PRIu32 " after=%" PRIu32 " B; DMA before=%" PRIu32 " after=%" PRIu32 " B",
             s_work.init_memory.internal_before.free_bytes, s_work.init_memory.internal_after.free_bytes,
             s_work.init_memory.dma_before.free_bytes, s_work.init_memory.dma_after.free_bytes);
    /* Before/after measures the whole init interval, not exact allocator cost. */
#else
    (void)system;
#endif
}

static void collect_cpu(unsigned core, hc_monitor_cpu_t *out)
{
    *out = (hc_monitor_cpu_t){0};
    TaskHandle_t idle = xTaskGetIdleTaskHandleForCore((BaseType_t)core);
    if (idle == NULL) {
        s_cpu_previous[core].valid = false;
        return;
    }
    TaskStatus_t status;
    const uint64_t before = (uint64_t)esp_timer_get_time();
    vTaskGetInfo(idle, &status, pdFALSE, eInvalid);
    const uint64_t after = (uint64_t)esp_timer_get_time();
    const uint64_t now = before + (after - before) / 2U;
    const uint64_t runtime = status.ulRunTimeCounter;
    if (s_cpu_previous[core].valid && now > s_cpu_previous[core].time_us &&
        runtime >= s_cpu_previous[core].idle_us) {
        const uint64_t elapsed = now - s_cpu_previous[core].time_us;
        const uint64_t idle_delta = runtime - s_cpu_previous[core].idle_us;
        out->interval_us = elapsed;
        /* Runtime is credited on context switch, not continuously. Allow
         * small endpoint skew; larger inconsistencies are explicitly N/A. */
        if (idle_delta <= elapsed || idle_delta - elapsed <= 2U * HC_TICK_US) {
            const uint64_t busy = idle_delta >= elapsed ? 0U : elapsed - idle_delta;
            /* Integer arithmetic, rounded to 0.1%; reject an implausibly long
             * interval before multiplication could overflow (~584 years). */
            if (elapsed <= UINT64_MAX / 1001U) {
                out->load_permille = (uint16_t)((busy * 1000U + elapsed / 2U) / elapsed);
                out->valid = true;
            }
        }
    }
    s_cpu_previous[core].valid = true;
    s_cpu_previous[core].time_us = now;
    s_cpu_previous[core].idle_us = runtime;
}

static hc_stack_status_t classify_stack(uint32_t hwm, uint32_t size)
{
    if (hwm > size || size == 0U) return HC_STACK_UNKNOWN;
    if (hwm <= HC_SYS_MONITOR_STACK_CRITICAL_BYTES) return HC_STACK_CRITICAL;
    if ((uint64_t)hwm * 100U <= (uint64_t)size * HC_SYS_MONITOR_STACK_WARN_PERCENT)
        return HC_STACK_WARNING;
    return HC_STACK_NORMAL;
}

static void collect_task(hc_task_id_t id, hc_monitor_task_t *out)
{
    *out = (hc_monitor_task_t){0};
    hc_task_registry_entry_t entry;
    if (!hc_tasks_get_entry(id, &entry)) return;
    out->registry_valid = true;
    out->operational = entry.operational;
    out->configured_core = (uint8_t)entry.config.core;
    out->configured_priority = (uint8_t)entry.config.priority;
    out->stack_bytes = entry.config.stack_bytes;
    out->startup_status = entry.startup_status;
    out->subsystem_status = entry.subsystem_status;
    out->progress = entry.progress;
    if (!entry.creation_succeeded || entry.handle == NULL) return;
    /* Foundation retains TCBs even for parked tasks; no task deletion. */
    TaskStatus_t status;
    vTaskGetInfo(entry.handle, &status, pdFALSE, eInvalid);
    out->priority = (uint32_t)status.uxCurrentPriority;
    out->affinity = (int32_t)xTaskGetCoreID(entry.handle);
    out->task_state = status.eCurrentState;
    out->stack_hwm_bytes = (uint32_t)uxTaskGetStackHighWaterMark(entry.handle);
    out->stack_status = classify_stack(out->stack_hwm_bytes, out->stack_bytes);
    out->runtime_valid = true;
}

static void collect_subsystems(hc_monitor_metrics_t *m)
{
    m->input_metrics_valid = hc_tasks_get_input_metrics(&m->input_metrics);
    m->input_progress_failed = hc_tasks_progress_failed(HC_TASK_MONITOR, HC_TASK_INPUT);
    hc_command_stats_t cmd;
    m->commands_valid = hc_commands_get_stats(&cmd);
    if (m->commands_valid) {
        m->queue_occupancy = cmd.occupancy;
        m->queue_high_water = cmd.approximate_high_water;
        m->commands_accepted = cmd.accepted;
        m->commands_busy = cmd.rejection_busy;
        m->commands_rejected = cmd.rejected_infrastructure;
        m->completed_unsupported = cmd.completed_unsupported;
        m->completed_safety_blocked = cmd.completed_safety_blocked;
        for (unsigned i = 0; i < HC_COMMAND_RESULT_COUNT; ++i)
            m->command_results[i] = cmd.completions[i];
        m->admission_not_ready = cmd.admission_rejected[HC_COMMAND_RESULT_NOT_READY];
        m->admission_invalid = cmd.admission_rejected[HC_COMMAND_RESULT_INVALID_ARGUMENT];
        m->admission_safety_blocked = cmd.admission_rejected[HC_COMMAND_RESULT_SAFETY_BLOCKED];
        m->command_last_valid = cmd.last_completion.valid;
        m->command_last_source = cmd.last_completion.source;
        m->command_last_operation = cmd.last_completion.operation;
        m->command_last_result = cmd.last_completion.result;
        m->command_last_identifier = cmd.last_completion.identifier;
    }
    m->control_valid = hc_snapshots_get_control(&m->control) && m->control.valid;
    if (m->control_valid) {
        m->standby = m->control.standby;
        m->control_status = m->control.control_status;
        m->power_status = m->control.power_status;
    }
    hc_render_state_t render;
    m->render_valid = hc_snapshots_get_render(&render) && render.valid;
    if (m->render_valid) {
        m->renderer_status = render.renderer_status;
        m->transport_status = render.transport_status;
        m->render_tx_permission = render.tx_permission;
    }
    hc_telemetry_snapshot_t telemetry;
    m->telemetry_valid = hc_snapshots_get_telemetry(&telemetry);
    m->current_valid = false;
    m->current_fresh = false;
    m->temperature_valid = false;
    m->temperature_fresh = false;
    m->energy_time_valid = false;
    if (m->telemetry_valid) {
        const int64_t now = esp_timer_get_time();
        m->telemetry_status = telemetry.telemetry_status;
        m->current = telemetry.current;
        m->temperature = telemetry.temperature;
        m->energy = telemetry.energy;
        if (m->energy.initialized && m->energy.release_us >= 0 && now >= m->energy.release_us) {
            m->energy_elapsed_us = (uint64_t)(now - m->energy.release_us);
            m->energy_time_valid = m->energy.accounted_us <= m->energy_elapsed_us &&
                m->energy.extrapolated_us <= m->energy.accounted_us &&
                m->energy.ac_accounted_us <= m->energy.accounted_us;
        }
        m->telemetry_publication_errors = telemetry.publication_errors;
        m->telemetry_input_read_errors = telemetry.input_read_errors;
        m->telemetry_safety_request_valid = telemetry.safety_request_valid;
        /* Read-time projection of retained results; no acquisition or renewal. */
        m->current.quality = hc_current_quality(&telemetry.current, telemetry.release_us, now);
        m->temperature.quality = hc_temperature_quality(&telemetry.temperature, telemetry.release_us, now);
        m->current_valid = m->current.quality.valid;
        m->temperature_valid = m->temperature.quality.valid;
        m->current_fresh = m->current.quality.fresh;
        m->temperature_fresh = m->temperature.quality.fresh;
        if (m->current_valid)
            m->current_age_us = (uint64_t)(now - telemetry.current.latest_attempt.completed_us);
        if (m->temperature_valid)
            m->temperature_age_us = (uint64_t)(now - telemetry.temperature.latest_attempt.sampled_us);
    }
    m->safety_valid = hc_snapshots_get_safety(&m->safety) &&
        m->safety.revision != 0 && m->safety.timestamp_us >= 0 &&
        m->safety.timestamp_us <= esp_timer_get_time();
    if (m->safety_valid) m->safety_status = m->safety.safety_status;
    hc_emergency_state_t emergency;
    m->emergency_valid = hc_emergency_get(&emergency);
    if (m->emergency_valid) {
        m->emergency_latched = emergency.latched;
        m->emergency_reason = emergency.reason;
        m->emergency_generation = emergency.generation;
        m->emergency_cause_flags = emergency.cause_flags;
    }
    const hc_monitor_task_t *comm = &m->tasks[HC_TASK_COMMUNICATION];
    m->communication_status = comm->registry_valid ? comm->subsystem_status :
        HC_SUBSYSTEM_UNIMPLEMENTED;
    m->communication_progress_valid = comm->registry_valid &&
        comm->startup_status != HC_STARTUP_DISABLED;
    if (m->communication_progress_valid)
        m->communication_progress_failed = hc_tasks_progress_failed(HC_TASK_MONITOR, HC_TASK_COMMUNICATION);
    /* Independently published owner metrics, not Control's mailbox. Native
     * snapshot time and completed count define the actual FPS interval. */
    m->render_metrics_valid = hc_snapshots_get_render_metrics(&m->render_metrics) &&
        m->render_metrics.valid;
    if (m->render_metrics_valid) {
        const int64_t now = esp_timer_get_time();
        const hc_render_snapshot_t *r = &m->render_metrics;
        m->render_metrics_valid = r->timestamp_us >= 0 && now >= r->timestamp_us;
        if (m->render_metrics_valid) {
            m->render_age_us = (uint64_t)(now - r->timestamp_us);
            m->transport_status = r->transport_status;
            m->renderer_status = r->transport_status; /* Engine validated before SPI PREPARE. */
            m->render_tx_permission = r->tx_permission;
            if (s_render_previous.valid)
                m->render_fps_valid = hc_render_rate_milli(s_render_previous.completed,
                    s_render_previous.timestamp_us, r->completed,
                    (uint64_t)r->timestamp_us, &m->render_fps_milli);
            if (!s_render_previous.valid || (uint64_t)r->timestamp_us > s_render_previous.timestamp_us) {
                s_render_previous.valid = true;
                s_render_previous.completed = r->completed;
                s_render_previous.timestamp_us = (uint64_t)r->timestamp_us;
            }
        }
    }
    m->communication_metrics_valid = hc_tasks_get_communication_metrics(&m->communication_metrics);
    const int64_t comm_now = esp_timer_get_time();
    if (m->communication_metrics_valid) {
        const int64_t stamp = m->communication_metrics.timestamp_us;
        m->communication_metrics_valid = stamp >= 0 && comm_now >= stamp;
        if (m->communication_metrics_valid) {
            m->communication_age_us = (uint64_t)(comm_now - stamp);
            m->communication_metrics_stale = m->communication_age_us >=
                hc_tasks_progress_timeout_us(HC_TASK_COMMUNICATION);
        }
    }
}

static void report_stack_transitions(const hc_monitor_metrics_t *m)
{
    for (hc_task_id_t id = HC_TASK_SAFETY; id < HC_TASK_COUNT; ++id) {
        const hc_monitor_task_t *task = &m->tasks[id];
        const hc_stack_status_t status = task->stack_status;
        if (status != s_stack_previous[id]) {
            if (status == HC_STACK_CRITICAL || status == HC_STACK_WARNING) {
                const hc_task_config_t *config = hc_tasks_get_config(id);
                ESP_LOGW(TAG, "STACK %s %s HWM=%" PRIu32 "/%" PRIu32 " B",
                         config != NULL ? config->name : "unknown",
                         status == HC_STACK_CRITICAL ? "CRITICAL" : "WARNING",
                         task->stack_hwm_bytes, task->stack_bytes);
            }
            s_stack_previous[id] = status;
        }
    }
}

#if HC_DIAG_UART_REPORT_ENABLED
#if HC_DIAG_CONTROL_ENABLED || HC_DIAG_POWER_ENABLED || HC_DIAG_RENDER_TRANSPORT_ENABLED || \
    HC_DIAG_TELEMETRY_ENABLED || HC_DIAG_SAFETY_ENABLED || HC_DIAG_COMMUNICATION_ENABLED || \
    (HC_DIAG_SYSTEM_ENABLED && HC_SYS_MONITOR_TASK_DETAILS)
static const char *status_name(hc_subsystem_status_t status)
{
    switch (status) {
    case HC_SUBSYSTEM_UNIMPLEMENTED: return "UNIMPLEMENTED";
    case HC_SUBSYSTEM_NOT_INITIALIZED: return "NOT_INITIALIZED";
    case HC_SUBSYSTEM_INITIALIZING: return "INITIALIZING";
    case HC_SUBSYSTEM_READY: return "READY";
    case HC_SUBSYSTEM_DEGRADED: return "DEGRADED";
    case HC_SUBSYSTEM_FAILED: return "FAILED";
    case HC_SUBSYSTEM_TIMEOUT: return "TIMEOUT";
    case HC_SUBSYSTEM_DISABLED: return "DISABLED";
    default: return "UNKNOWN";
    }
}

#endif

#if HC_DIAG_SAFETY_ENABLED
static const char *protection_name(hc_protection_condition_t condition)
{
    switch (condition) {
    case HC_PROTECTION_NORMAL: return "NORMAL";
    case HC_PROTECTION_WARNING: return "WARNING";
    case HC_PROTECTION_PENDING: return "PENDING";
    case HC_PROTECTION_CONFIRMED: return "CONFIRMED";
    case HC_PROTECTION_UNAVAILABLE: return "UNAVAILABLE";
    default: return "UNKNOWN";
    }
}

static void report_protection_channel(const char *name, const hc_protection_channel_t *c,
                                      bool request_valid, bool requested)
{
    ESP_LOGI(TAG, "SAFETY %s Condition=%s Health=%d Qualified=%u Warning=%u Pending=%u "
             "Samples=%" PRIu32 " ConfirmationUs=%" PRIu64 " LastSeq=%" PRIu64 " Requested=%s",
             name, protection_name(c->condition), (int)c->quality.health,
             (unsigned)c->qualified, (unsigned)c->warning, (unsigned)c->pending,
             c->confirming_samples, c->confirmation_us, c->last_sequence,
             request_valid ? (requested ? "ACCELERATED" : "NORMAL") : "N/A");
}
#endif

#if HC_DIAG_TELEMETRY_ENABLED
static const char *acquisition_mode_name(hc_acquisition_mode_t mode)
{
    switch (mode) {
    case HC_ACQUISITION_NORMAL: return "NORMAL";
    case HC_ACQUISITION_ACCELERATED: return "ACCELERATED";
    case HC_ACQUISITION_RETRY: return "RETRY";
    case HC_ACQUISITION_DISABLED: return "DISABLED";
    default: return "UNKNOWN";
    }
}

static const char *sensor_health_name(hc_sensor_health_t health)
{
    switch (health) {
    case HC_SENSOR_INITIALIZING: return "INITIALIZING";
    case HC_SENSOR_NOT_SAMPLED: return "NOT_SAMPLED";
    case HC_SENSOR_HEALTHY: return "HEALTHY";
    case HC_SENSOR_ACQUIRING: return "ACQUIRING";
    case HC_SENSOR_ACQUISITION_FAILED: return "ACQUISITION_FAILED";
    case HC_SENSOR_STALE: return "STALE";
    case HC_SENSOR_DISABLED: return "DISABLED";
    case HC_SENSOR_INVALID_TIMESTAMP: return "INVALID_TIMESTAMP";
    default: return "UNKNOWN";
    }
}

static void report_sensor_quality(const char *channel, hc_sensor_quality_t q,
                                  hc_acquisition_mode_t mode, bool request_valid,
                                  bool accelerated)
{
    ESP_LOGI(TAG, "TELEMETRY %s Health=%s Requested=%s Mode=%s Fresh=%u Overdue=%u Usable=%u Grace=%u",
             channel, sensor_health_name(q.health),
             request_valid ? (accelerated ? "ACCELERATED" : "NORMAL") : "N/A",
             acquisition_mode_name(mode), (unsigned)q.fresh, (unsigned)q.overdue,
             (unsigned)q.usable, (unsigned)q.initial_grace);
}

static void report_current_context(const char *which, const hc_measurement_context_t *c)
{
    if (!c->valid) return;
    ESP_LOGI(TAG, "TELEMETRY Current context %s PowerState=%d ContextRev=%" PRIu64
             " PowerRev=%" PRIu64 " SettingsRev=%" PRIu64 " Pending=%u",
             which, (int)c->power_state, c->power_context_revision, c->power_completion_revision,
             c->settings_revision, (unsigned)c->settings_pending);
    if (c->presentation_valid)
        ESP_LOGI(TAG, "TELEMETRY Current confirmed %s Rev=%" PRIu64 " Brightness=%u Effect=%u Parameter=%" PRId32,
                 which, c->confirmed_settings_revision, (unsigned)c->brightness,
                 (unsigned)c->effect_id, c->parameter);
}

/* Read-only display projection: whole micro-Wh are truncated, the exact
 * fractional numerator remains in the owner snapshot. No integration here. */
static void report_energy(const hc_monitor_metrics_t *m)
{
    const hc_energy_snapshot_t *e = &m->energy;
    if (!m->telemetry_valid || !e->initialized) {
        ESP_LOGI(TAG, "TELEMETRY Energy=N/A");
        return;
    }
    ESP_LOGI(TAG, "TELEMETRY Energy DC session=%" PRIu64 "uWh active=%" PRIu64
             "uWh standby=%" PRIu64 "uWh unclassified=%" PRIu64 "uWh Overflow=%u",
             e->session.uwh, e->active.uwh, e->standby.uwh, e->unclassified.uwh,
             (unsigned)e->dc_overflow);
    ESP_LOGI(TAG, "TELEMETRY Energy intervals=%" PRIu64 " skipped=%" PRIu64
             " accounted=%" PRIu64 "us extrapolated=%" PRIu64 "us",
             e->intervals_accounted, e->intervals_skipped, e->accounted_us, e->extrapolated_us);
    if (m->energy_time_valid && m->energy_elapsed_us) {
        const double elapsed = (double)m->energy_elapsed_us;
        ESP_LOGI(TAG, "TELEMETRY Energy elapsed=%" PRIu64 "us unaccounted=%" PRIu64
                 "us DC coverage=%.1f%% AC coverage=%.1f%%",
                 m->energy_elapsed_us, m->energy_elapsed_us - e->accounted_us,
                 100.0 * (double)e->accounted_us / elapsed,
                 100.0 * (double)e->ac_accounted_us / elapsed);
    } else ESP_LOGI(TAG, "TELEMETRY Energy elapsed/unaccounted/coverage=N/A");
    if (e->accounted_us) {
        const double uwh = (double)e->session.uwh +
            (double)e->session.remainder / (double)HC_ENERGY_DENOMINATOR;
        ESP_LOGI(TAG, "TELEMETRY Energy AvgDC=%.3fW", uwh * 3600.0 / (double)e->accounted_us);
    } else ESP_LOGI(TAG, "TELEMETRY Energy AvgDC=N/A");
    if (e->peak_valid)
        ESP_LOGI(TAG, "TELEMETRY Energy peak current=%" PRIu64 "uA peak DC=%" PRIu64 "uW (batch)",
                 e->peak_current_ua, e->peak_power_uw);
    else ESP_LOGI(TAG, "TELEMETRY Energy peaks=N/A");
    if (!e->psu_model_qualified) {
        ESP_LOGI(TAG, "TELEMETRY PSU Model=UNQUALIFIED Loss=N/A AC=N/A Efficiency=N/A PSU Energy=N/A AC Energy=N/A");
        return;
    }
    if (e->ac_power_valid && m->current.quality.usable &&
        e->last_attempt_sequence == m->current.latest_attempt.sequence) {
        ESP_LOGI(TAG, "TELEMETRY PSU Loss=%" PRIu64 "uW AC=%" PRIu64 "uW (estimated)",
                 e->psu_loss_uw, e->ac_power_uw);
        if (e->ac_power_uw)
            ESP_LOGI(TAG, "TELEMETRY PSU Efficiency=%.1f%% (estimated)",
                     100.0 * (double)m->current.latest_attempt.power_uw / (double)e->ac_power_uw);
        else ESP_LOGI(TAG, "TELEMETRY PSU Efficiency=N/A");
    } else ESP_LOGI(TAG, "TELEMETRY PSU Loss=N/A AC=N/A Efficiency=N/A");
    if (e->ac_accounted_us)
        ESP_LOGI(TAG, "TELEMETRY PSU Energy=%" PRIu64 "uWh AC Energy=%" PRIu64
                 "uWh AC accounted=%" PRIu64 "us Overflow=%u (estimated)",
                 e->psu_loss.uwh, e->ac.uwh, e->ac_accounted_us, (unsigned)e->ac_overflow);
    else ESP_LOGI(TAG, "TELEMETRY PSU Energy=N/A AC Energy=N/A Overflow=%u", (unsigned)e->ac_overflow);
}
#endif

#if HC_DIAG_SYSTEM_ENABLED
static void format_cpu(char text[12], const hc_monitor_cpu_t *cpu)
{
    if (cpu->valid) (void)snprintf(text, 12, "%u.%u%%",
        (unsigned)(cpu->load_permille / 10U), (unsigned)(cpu->load_permille % 10U));
    else (void)snprintf(text, 12, "N/A");
}

#endif

#if HC_DIAG_RENDER_TRANSPORT_ENABLED
static void format_timing(char text[64], const hc_render_timing_t *timing)
{
    if (!timing->count) (void)snprintf(text, 64, "N/A");
    else (void)snprintf(text, 64, "%" PRIu64 "/%" PRIu64 "/%" PRIu64,
        timing->sum_us / timing->count, timing->min_us, timing->max_us);
}

#endif

#if HC_DIAG_PRESENTATION_ENABLED
static void format_revision(char text[24], bool valid, uint64_t revision)
{
    if (valid) (void)snprintf(text, 24, "%" PRIu64, revision);
    else (void)snprintf(text, 24, "N/A");
}

#endif

#if HC_DIAG_RENDER_TRANSPORT_ENABLED
static void report_render(const hc_monitor_metrics_t *m)
{
    if (!m->render_metrics_valid) {
        ESP_LOGI(TAG, "RENDER transport/metrics=N/A");
        return;
    }
    const hc_render_snapshot_t *r = &m->render_metrics;
    char actual[16], target[16];
    if (m->render_fps_valid)
        (void)snprintf(actual, sizeof actual, "%" PRIu32 ".%03" PRIu32,
            m->render_fps_milli / 1000U, m->render_fps_milli % 1000U);
    else (void)snprintf(actual, sizeof actual, "N/A");
    if (r->requested_valid) {
        const uint32_t rate = r->period_us == HC_RENDER_30FPS_PERIOD_US ? 30000U :
                              r->period_us ? 1000000000U / r->period_us : 0U;
        (void)snprintf(target, sizeof target, "%" PRIu32 ".%03" PRIu32, rate / 1000U, rate % 1000U);
    } else (void)snprintf(target, sizeof target, "N/A");
    ESP_LOGI(TAG, "RENDER Transport=%s TX=%s Schedule=%s FPS target/actual=%s/%s Age=%" PRIu64 "us",
        status_name(r->transport_status), r->tx_permission ? "PERMITTED" : "LOCKED",
        r->scheduling_active ? "ACTIVE" : "IDLE", target, actual, m->render_age_us);
    ESP_LOGI(TAG, "SPI requested=%" PRIu32 "Hz driver=%" PRIu32 "kHz frame/max=%" PRIu32 "/%" PRIu32 "B reset=%" PRIu32 "us(calc) DMA free/ready/outstanding/quarantine=%u/%u/%u/%u of %u maxOutstanding=%u",
        r->requested_hz, r->driver_khz, r->frame_bytes, r->max_transfer_bytes, r->reset_us,
        (unsigned)r->free_count, (unsigned)r->ready_count, (unsigned)r->outstanding_count,
        (unsigned)r->quarantine_count, (unsigned)r->buffer_count, (unsigned)r->max_outstanding);
    ESP_LOGI(TAG, "RENDER memory Framebuffer/LUT/DMA=%" PRIu32 "/%" PRIu32 "/%" PRIu32 "B; prepared/submitted/completed/returned=%" PRIu64 "/%" PRIu64 "/%" PRIu64 "/%" PRIu64 " missed=%" PRIu64 " dropped=%" PRIu64,
        r->framebuffer_bytes, r->lut_bytes, r->dma_storage_bytes, r->prepared, r->submitted, r->completed, r->returned, r->missed, r->dropped);
    if (r->fire_stats_valid)
        ESP_LOGI(TAG, "RENDER Fire frozenPixels=%" PRIu32 "B steps=%" PRIu64 " droppedSteps=%" PRIu64 " catchupLimitHits=%" PRIu64,
            r->frozen_frame_bytes, r->fire_steps, r->fire_dropped_steps, r->fire_catchup_hits);
    else ESP_LOGI(TAG, "RENDER Fire=N/A");
    char a[64], b[64];
    format_timing(a, &r->render_time); format_timing(b, &r->encode_time);
    ESP_LOGI(TAG, "RENDER us avg/min/max generate=%s encode=%s", a, b);
    format_timing(a, &r->tx_time); format_timing(b, &r->frame_interval);
    ESP_LOGI(TAG, "RENDER us avg/min/max TX=%s completionInterval=%s", a, b);
    format_timing(a, &r->jitter);
    ESP_LOGI(TAG, "RENDER us avg/min/max submissionLateness=%s; errors encode/TX/timeout=%" PRIu64 "/%" PRIu64 "/%" PRIu64 " faultRecords=%" PRIu32,
        a, r->encode_errors, r->tx_errors, r->timeouts, r->fault_count);
    if (r->fault_count)
        ESP_LOGI(TAG, "RENDER fault first=%" PRIu32 "/%" PRId32 "@%" PRId64 "us last=%" PRIu32 "/%" PRId32 "@%" PRId64 "us",
            r->first_fault, r->first_error, r->first_fault_us, r->last_fault, r->last_error, r->last_fault_us);
}

#endif

#if HC_DIAG_PRESENTATION_ENABLED
static void report_presentation(const hc_monitor_metrics_t *m)
{
    if (!m->render_metrics_valid) {
        ESP_LOGI(TAG, "PRESENTATION N/A");
        return;
    }
    const hc_render_snapshot_t *r = &m->render_metrics;
    char req[24], prep[24], sub[24], done[24];
    format_revision(req, r->requested_valid, r->requested_revision);
    format_revision(prep, r->prepared_valid, r->prepared_revision);
    format_revision(sub, r->submitted_valid, r->submitted_revision);
    format_revision(done, r->completed_valid, r->completed_revision);
    ESP_LOGI(TAG, "PRESENTATION revisions requested/prepared/submitted/completed=%s/%s/%s/%s mandatoryHeld=%u",
        req, prep, sub, done, (unsigned)r->mandatory_completion.valid);
}

#endif

#if HC_DIAG_SYSTEM_ENABLED
static void report_system(const hc_monitor_metrics_t *m)
{
    char cpu0[12], cpu1[12], stack[HC_TASK_COUNT][12];
    format_cpu(cpu0, &m->cpu[0]);
    format_cpu(cpu1, &m->cpu[1]);
    for (unsigned i = 0; i < HC_TASK_COUNT; ++i) {
        if (m->tasks[i].runtime_valid)
            (void)snprintf(stack[i], sizeof stack[i], "%" PRIu32, m->tasks[i].stack_hwm_bytes);
        else (void)snprintf(stack[i], sizeof stack[i], "N/A");
    }
    ESP_LOGI(TAG, "Uptime=%" PRIu64 "s CPU0=%s CPU1=%s Sample=%" PRIu64 " Interval=%" PRIu64 "ms",
             m->uptime_us / 1000000U, cpu0, cpu1, m->sample_count, m->sample_interval_us / 1000U);
    ESP_LOGI(TAG, "HEAP internal Free=%" PRIu32 " Min=%" PRIu32 " Largest=%" PRIu32 " | DMA Free=%" PRIu32 " Min=%" PRIu32 " Largest=%" PRIu32 " B",
             m->internal_heap.free_bytes, m->internal_heap.minimum_free_bytes, m->internal_heap.largest_free_block,
             m->dma_heap.free_bytes, m->dma_heap.minimum_free_bytes, m->dma_heap.largest_free_block);
    ESP_LOGI(TAG, "STACK HWM B: Safety=%s Control=%s Telemetry=%s Input=%s Monitor=%s Render=%s Communication=%s",
             stack[HC_TASK_SAFETY], stack[HC_TASK_CONTROL], stack[HC_TASK_TELEMETRY],
             stack[HC_TASK_INPUT], stack[HC_TASK_MONITOR], stack[HC_TASK_RENDER],
             stack[HC_TASK_COMMUNICATION]);
    ESP_LOGI(TAG, "MON Collect=%" PRIu64 "us Max=%" PRIu64 "us Missed=%" PRIu64 " PublishErrors=%" PRIu64,
             m->collection_us, m->max_collection_us, m->missed_samples, m->publication_errors);
#if HC_SYS_MONITOR_TASK_DETAILS
    for (hc_task_id_t id = HC_TASK_SAFETY; id < HC_TASK_COUNT; ++id) {
        const hc_monitor_task_t *t = &m->tasks[id];
        const hc_task_config_t *cfg = hc_tasks_get_config(id);
        const char *name = cfg != NULL ? cfg->name : "unknown";
        if (t->runtime_valid) {
            ESP_LOGI(TAG, "TASK %s affinity=%" PRId32 " priority=%" PRIu32 " state=%d HWM=%" PRIu32 "/%" PRIu32 " B lifecycle=%d subsystem=%s",
                     name, t->affinity, t->priority, (int)t->task_state,
                     t->stack_hwm_bytes, t->stack_bytes, (int)t->startup_status, status_name(t->subsystem_status));
        } else ESP_LOGI(TAG, "TASK %s runtime=N/A lifecycle=%d subsystem=%s", name,
                        (int)t->startup_status, status_name(t->subsystem_status));
    }
    ESP_LOGI(TAG, "HEAP internal total=%" PRIu32 " allocated/free blocks=%" PRIu32 "/%" PRIu32 " DMA total=%" PRIu32 " allocated/free blocks=%" PRIu32 "/%" PRIu32,
             m->internal_heap.total_bytes, m->internal_heap.allocated_blocks, m->internal_heap.free_blocks,
             m->dma_heap.total_bytes, m->dma_heap.allocated_blocks, m->dma_heap.free_blocks);
#endif
#if HC_SYS_MONITOR_PROFILING
    if (m->previous_report_valid) {
        ESP_LOGI(TAG, "PROFILE previous report=%" PRIu64 "us max=%" PRIu64 "us", m->previous_report_us, m->max_report_us);
    }
#endif
}

#endif

#if HC_DIAG_COMMANDS_ENABLED
static void report_commands(const hc_monitor_metrics_t *m)
{
    if (m->commands_valid) {
        ESP_LOGI(TAG, "CMD Queue=%" PRIu32 "/%u Peak~=%" PRIu32 " Accepted=%" PRIu32 " Busy=%" PRIu32 " Rejected=%" PRIu32 " Unsupported=%" PRIu32 " SafetyBlocked=%" PRIu32,
                 m->queue_occupancy, (unsigned)HC_COMMAND_FIFO_LENGTH, m->queue_high_water,
                 m->commands_accepted, m->commands_busy, m->commands_rejected,
                 m->completed_unsupported, m->completed_safety_blocked);
        ESP_LOGI(TAG, "CMD Admission NotReady=%" PRIu32 " InvalidArgument=%" PRIu32
                 " SafetyBlocked=%" PRIu32, m->admission_not_ready, m->admission_invalid,
                 m->admission_safety_blocked);
        const uint32_t *r = m->command_results;
        ESP_LOGI(TAG, "CMD Results Executed=%" PRIu32 " NoChange=%" PRIu32
                 " NotReady=%" PRIu32 " InvalidArgument=%" PRIu32 " InvalidState=%" PRIu32
                 " Expired=%" PRIu32 " Busy=%" PRIu32 " FaultBlocked=%" PRIu32
                 " Interrupted=%" PRIu32 " Failed=%" PRIu32,
                 r[HC_COMMAND_RESULT_EXECUTED], r[HC_COMMAND_RESULT_NO_CHANGE],
                 r[HC_COMMAND_RESULT_NOT_READY], r[HC_COMMAND_RESULT_INVALID_ARGUMENT],
                 r[HC_COMMAND_RESULT_INVALID_STATE], r[HC_COMMAND_RESULT_EXPIRED],
                 r[HC_COMMAND_RESULT_BUSY], r[HC_COMMAND_RESULT_FAULT_BLOCKED],
                 r[HC_COMMAND_RESULT_INTERRUPTED], r[HC_COMMAND_RESULT_FAILED]);
        if (m->command_last_valid)
            ESP_LOGI(TAG, "CMD Last ID=%" PRIu32 " Operation=%d Result=%d Source=%d",
                m->command_last_identifier, (int)m->command_last_operation, (int)m->command_last_result,
                (int)m->command_last_source);
        else ESP_LOGI(TAG, "CMD Last=N/A");
    } else ESP_LOGI(TAG, "CMD N/A");
}

#endif

static void report(const hc_system_snapshot_t *system)
{
    const hc_monitor_metrics_t *m = &system->monitor;
    /* These switches select output only. Collection, owner snapshots,
     * emergency notifications and retained faults do not consult these switches. */
#if HC_DIAG_SYSTEM_ENABLED
    report_system(m);
    for (unsigned i = 0; i < HC_TASK_COUNT; ++i) {
        const hc_monitor_task_t *t = &m->tasks[i];
        const hc_task_progress_t *p = &t->progress;
        const hc_task_config_t *cfg = hc_tasks_get_config((hc_task_id_t)i);
        const char *name = cfg ? cfg->name : "N/A";
        const char *wdt = !p->wdt_required ? "N/A" :
            !p->wdt_attempted ? "PENDING" : p->wdt_registered && !p->wdt_error ? "REGISTERED" : "FAILED";
        if (p->valid && p->timestamp_us >= 0 && system->timestamp_us >= p->timestamp_us)
            ESP_LOGI(TAG, "PROGRESS %s TWDT=%s Error=%" PRId32 " Age=%" PRIu64 "us Count=%" PRIu32
                " Max=%" PRIu32 "us LateIntervals=%" PRIu32 " Deadline=%" PRIu32 "us",
                name, wdt, p->wdt_error, (uint64_t)(system->timestamp_us - p->timestamp_us),
                p->count, p->max_interval_us, p->late_intervals,
                hc_tasks_progress_timeout_us((hc_task_id_t)i));
        else ESP_LOGI(TAG, "PROGRESS %s TWDT=%s Error=%" PRId32 " Age=N/A", name, wdt, p->wdt_error);
    }
#endif
#if HC_DIAG_CONTROL_ENABLED
    ESP_LOGI(TAG, "CONTROL Status=%s",
             m->control_valid ? status_name(m->control_status) : "N/A");
    if (m->control_valid && m->control.settings_valid) {
        const hc_control_state_t *c = &m->control;
        ESP_LOGI(TAG, "CONTROL Desired Brightness=%u/255 Animation=0x%04x Parameter=%" PRId32
                 " SettingsRev=%" PRIu64 " Presentation=%s",
                 (unsigned)c->desired_brightness, (unsigned)c->desired_animation_id,
                 c->desired_parameter, c->desired_settings_revision,
                 c->measurement_context.settings_pending ? "PENDING" :
                 c->measurement_context.presentation_valid ? "CONFIRMED" : "N/A");
        ESP_LOGI(TAG, "CONTROL ContextValid=%u PowerState=%d PowerRev=%" PRIu64
                 " CompletionRev=%" PRIu64 " PublicationErrors=%" PRIu32,
                 (unsigned)c->measurement_context.valid, (int)c->measurement_context.power_state,
                 c->measurement_context.power_context_revision,
                 c->measurement_context.power_completion_revision, c->publication_errors);
    } else ESP_LOGI(TAG, "CONTROL Desired=N/A");
#endif
#if HC_DIAG_COMMANDS_ENABLED
    report_commands(m);
#endif
#if HC_DIAG_POWER_ENABLED
    ESP_LOGI(TAG, "POWER Status=%s Standby=%s BootInactiveCommandsAccepted=%s TXAdmissionSnapshot=%s",
             m->control_valid ? status_name(m->power_status) : "N/A",
             m->control_valid ? (m->standby ? "YES" : "NO") : "N/A",
             system->gpio_inactive_commands_confirmed ? "YES" : "NO",
             m->render_metrics_valid ? (m->render_tx_permission ? "PERMITTED" : "LOCKED") : "N/A");
    if (m->control_valid && m->control.settings_valid) {
        const hc_power_snapshot_t *p = &m->control.power;
        ESP_LOGI(TAG, "POWER State=%d Phase=%d Gate=%s /OE=%s (commanded) StartBlockers=0x%08" PRIx32 " Faults=0x%08" PRIx32,
                 (int)m->control.measurement_context.power_state, (int)p->phase,
                 p->gate == HC_POWER_OUTPUT_LOW ? "LOW" : p->gate == HC_POWER_OUTPUT_HIGH ? "HIGH" : "N/A",
                 p->oe == HC_POWER_OUTPUT_LOW ? "LOW" : p->oe == HC_POWER_OUTPUT_HIGH ? "HIGH" : "N/A",
                 p->start_blockers, p->faults);
    } else ESP_LOGI(TAG, "POWER Outputs=N/A");
#endif
#if HC_DIAG_PRESENTATION_ENABLED
    report_presentation(m);
#endif
#if HC_DIAG_RENDER_TRANSPORT_ENABLED
    ESP_LOGI(TAG, "RENDER Animation=%s", m->render_valid ? status_name(m->renderer_status) : "N/A");
    report_render(m);
#endif
#if HC_DIAG_TELEMETRY_ENABLED
    ESP_LOGI(TAG, "TELEMETRY Status=%s Current=%s Temp=%s",
             m->telemetry_valid ? status_name(m->telemetry_status) : "N/A",
             m->current_valid ? "VALID" : "N/A", m->temperature_valid ? "VALID" : "N/A");
    if (m->telemetry_valid && m->telemetry_status != HC_SUBSYSTEM_UNIMPLEMENTED) {
        const hc_current_channel_t *c = &m->current;
        const hc_current_measurement_t *a = &c->latest_attempt;
        ESP_LOGI(TAG, "TELEMETRY ADC Status=%s Enabled=%u Init=%u Cal=%u Acquiring=%u InitErr=%" PRId32 " CalErr=%" PRId32 " PublishErrors=%" PRIu32,
                 status_name(c->status), (unsigned)c->enabled, (unsigned)c->initialized,
                 (unsigned)c->calibration_available, (unsigned)c->acquiring,
                 c->initialization_error, c->calibration_error, m->telemetry_publication_errors);
        report_sensor_quality("Current", c->quality, c->mode, m->telemetry_safety_request_valid,
                              c->acceleration_requested);
        ESP_LOGI(TAG, "TELEMETRY Current PendingRequests=0x%02x Coalesced=%" PRIu32
                 " InputReadErrors=%" PRIu32, (unsigned)c->pending_requests,
                 c->coalesced_requests, m->telemetry_input_read_errors);
        if (a->available) {
            ESP_LOGI(TAG, "TELEMETRY Current context Complete=%u Changed=%u Settled=%s",
                     (unsigned)a->context_complete, (unsigned)a->context_changed,
                     a->context_complete ? (a->settled ? "YES" : "NO") : "N/A");
            report_current_context("start", &a->start_context);
            report_current_context("end", &a->end_context);
            ESP_LOGI(TAG, "TELEMETRY Current attempt=%" PRIu64 " LastSuccess=%" PRIu64 " Samples=%u valid/%u failed Error=%" PRId32 " Saturated=%u",
                     a->sequence, c->last_success.sequence, (unsigned)a->valid_samples,
                     (unsigned)a->failed_samples, a->error, (unsigned)a->saturated);
            if (a->raw_valid) ESP_LOGI(TAG, "TELEMETRY ADC raw=%" PRId32, a->latest_raw);
            if (a->voltage_valid) ESP_LOGI(TAG, "TELEMETRY ADC latest=%" PRId32 "mV", a->latest_mv);
            if (a->statistics_valid)
                ESP_LOGI(TAG, "TELEMETRY ADC mean/min/max=%" PRId32 "/%" PRId32 "/%" PRId32 "mV",
                         a->mean_mv, a->min_mv, a->max_mv);
            if (m->current_valid)
                ESP_LOGI(TAG, "TELEMETRY I=%" PRId64 "uA DC=%" PRId64 "uW Age=%" PRIu64 "ms Fresh=%u Extrapolated=%u Negative=%u",
                         a->current_ua, a->power_uw, m->current_age_us / 1000U,
                         (unsigned)m->current_fresh, (unsigned)a->extrapolated, (unsigned)a->negative);
        }
    }
    if (m->telemetry_valid && m->telemetry_status != HC_SUBSYSTEM_UNIMPLEMENTED) {
        const hc_temperature_channel_t *c = &m->temperature;
        const hc_temperature_measurement_t *a = &c->latest_attempt;
        ESP_LOGI(TAG, "TELEMETRY DS18B20 Status=%s Enabled=%u Init=%u Acquiring=%u InitErr=%" PRId32,
                 status_name(c->status), (unsigned)c->enabled, (unsigned)c->initialized,
                 (unsigned)c->acquiring, c->initialization_error);
        report_sensor_quality("Temperature", c->quality, c->mode,
                              m->telemetry_safety_request_valid, c->acceleration_requested);
        if (a->available) {
            ESP_LOGI(TAG, "TELEMETRY Temperature attempt=%" PRIu64 " LastSuccess=%" PRIu64 " SensorStatus=%d Error=%" PRId32,
                     a->sequence, c->last_success.sequence, (int)a->sensor_status, a->error);
            if (a->started_us >= 0 && a->completed_us >= a->started_us)
                ESP_LOGI(TAG, "TELEMETRY Temperature cycle=%" PRIu64 "ms",
                         (uint64_t)(a->completed_us - a->started_us) / 1000U);
            if (m->temperature_valid)
                ESP_LOGI(TAG, "TELEMETRY T=%.4fC Q4=%d Age=%" PRIu64 "ms Fresh=%u",
                         (double)a->temperature_q4 / 16.0, (int)a->temperature_q4,
                         m->temperature_age_us / 1000U, (unsigned)m->temperature_fresh);
        }
    }
    report_energy(m);
#endif
#if HC_DIAG_SAFETY_ENABLED
    const hc_safety_snapshot_t *s = &m->safety;
    const char *protection = "N/A";
    if (m->emergency_valid && m->emergency_latched) protection = "RED";
    else if (m->emergency_valid && m->safety_valid)
        protection = s->safety_status == HC_SUBSYSTEM_READY &&
            !s->current.warning && !s->temperature.warning ? "GREEN" : "YELLOW";
    ESP_LOGI(TAG, "SAFETY Status=%s Latch=%s Protection=%s",
             m->safety_valid ? status_name(m->safety_status) : "N/A",
             m->emergency_valid ? (m->emergency_latched ? "SET" : "CLEAR") : "N/A", protection);
    if (m->emergency_valid)
        ESP_LOGI(TAG, "SAFETY Generation=%" PRIu32 " FirstCause=%d Flags=0x%08" PRIx32,
                 m->emergency_generation, (int)m->emergency_reason, m->emergency_cause_flags);
    if (m->safety_valid) {
        report_protection_channel("Current", &s->current, s->acquisition_request_valid, s->current_accelerated);
        report_protection_channel("Temperature", &s->temperature, s->acquisition_request_valid, s->temperature_accelerated);
        ESP_LOGI(TAG, "SAFETY ServiceIntervalUs=%" PRIu64 " Max=%" PRIu64
                 " InputReadErrors=%" PRIu32 " PublicationErrors=%" PRIu32,
                 s->service_interval_us, s->max_service_interval_us,
                 s->input_read_errors, s->publication_errors);
        if (s->trip.valid) {
            if (s->trip.current_valid)
                ESP_LOGI(TAG, "SAFETY Trip current=%" PRId64 " uA", s->trip.current_ua);
            else ESP_LOGI(TAG, "SAFETY Trip current=N/A");
            if (s->trip.temperature_valid)
                ESP_LOGI(TAG, "SAFETY Trip temperature=%d/16 C", (int)s->trip.temperature_q4);
            else ESP_LOGI(TAG, "SAFETY Trip temperature=N/A");
        }
        ESP_LOGI(TAG, "SAFETY ProgressFaults=0x%08" PRIx32 " Optional=0x%08" PRIx32,
                 s->progress_faults, s->optional_progress_faults);
        if (s->emergency_latched)
            ESP_LOGI(TAG, "SAFETY Recovery Eligible=%u Blockers=0x%08" PRIx32
                " Requests=%" PRIu32 " Denied=%" PRIu32 " Provisional=%" PRIu32 " Cancelled=%" PRIu32,
                (unsigned)s->recovery_eligible, s->recovery_blockers, s->recovery_requests,
                s->recovery_denied, s->recovery_provisional, s->recovery_cancelled);
        else ESP_LOGI(TAG, "SAFETY Recovery=N/A (no retained latch)");
        ESP_LOGI(TAG, "SAFETY Recovery Committed=%" PRIu32 " Consumed=%" PRIu32,
            s->recovery_committed, s->recovery_consumed);
        const hc_shutdown_record_t *off = &s->shutdown;
        if (off->valid) {
            ESP_LOGI(TAG, "SAFETY Shutdown Generation=%" PRIu32 " Complete=%u AlreadyInactive=%u Faults=0x%08" PRIx32
                     " Accepted=%" PRId64 "us Started=%" PRId64 "us",
                     off->generation, (unsigned)off->complete, (unsigned)off->already_inactive,
                     off->faults, off->accepted_us, off->started_us);
            if (off->oe_attempted)
                ESP_LOGI(TAG, "SAFETY Shutdown /OE HIGH at=%" PRId64 "us Error=%" PRId32, off->oe_command_us, off->oe_error);
            else ESP_LOGI(TAG, "SAFETY Shutdown /OE command=N/A");
            if (off->gate_attempted)
                ESP_LOGI(TAG, "SAFETY Shutdown Gate LOW at=%" PRId64 "us Error=%" PRId32, off->gate_command_us, off->gate_error);
            else ESP_LOGI(TAG, "SAFETY Shutdown Gate command=N/A");
            if (off->oe_retry_attempted)
                ESP_LOGI(TAG, "SAFETY Shutdown /OE best effort Error=%" PRId32, off->oe_retry_error);
            if (off->complete)
                ESP_LOGI(TAG, "SAFETY Shutdown Completed=%" PRId64 "us (software result only)", off->completed_us);
        } else ESP_LOGI(TAG, "SAFETY Shutdown=N/A");
    }
#endif
#if HC_DIAG_INPUT_AUDIO_ENABLED
    const hc_monitor_task_t *input = &m->tasks[HC_TASK_INPUT];
    const char *operational = input->registry_valid ? (input->operational ? "YES" : "NO") : "N/A";
    ESP_LOGI(TAG, "INPUT TaskOperational=%s ProgressFault=%u", operational,
             (unsigned)m->input_progress_failed);
    if (m->input_metrics_valid) {
        const hc_input_metrics_t *v = &m->input_metrics;
        if (v->timestamp_us >= 0 && system->timestamp_us >= v->timestamp_us)
            ESP_LOGI(TAG, "INPUT MetricsAge=%" PRIu64 "us", (uint64_t)(system->timestamp_us - v->timestamp_us));
        else ESP_LOGI(TAG, "INPUT MetricsAge=N/A");
        ESP_LOGI(TAG, "INPUT EC11=%s VC02=%s Buzzer=%s Mode=%u Alarm=%u",
            v->encoder_available ? "READY" : "UNAVAILABLE",
            v->voice_available ? "READY" : "UNAVAILABLE",
            v->buzzer_available ? "READY" : "UNAVAILABLE",
            (unsigned)v->mode, (unsigned)v->alarm_active);
        ESP_LOGI(TAG, "INPUT EC11 Steps=%" PRIu32 " Invalid=%" PRIu32 " Dropped=%" PRIu32
            " ButtonEvents=%" PRIu32 " Accepted=%" PRIu32 " Rejected=%" PRIu32 " Error=%" PRId32,
            v->steps, v->invalid_transitions, v->dropped_events, v->button_events,
            v->local_accepted, v->local_rejected, v->encoder_error);
        ESP_LOGI(TAG, "INPUT FeedbackTaken=%" PRIu32 " Accepted=%" PRIu32 " Rejected=%" PRIu32 " MailboxDropped=%" PRIu32,
            v->feedback_taken, v->feedback_accepted, v->feedback_rejected, v->feedback_dropped);
        if (v->last_admission_valid)
            ESP_LOGI(TAG, "INPUT EC11 LastCommand=%" PRIu32 " Admission=%u",
                v->last_identifier, (unsigned)v->last_admission);
        ESP_LOGI(TAG, "INPUT VC02 Valid=%" PRIu32 " Invalid=%" PRIu32 " Unknown=%" PRIu32
            " UARTError=%" PRIu32 " Flush=%" PRIu32 " Accepted=%" PRIu32
            " Rejected=%" PRIu32 " Error=%" PRId32 " BuzzerError=%" PRId32,
            v->voice_valid, v->voice_invalid, v->voice_unknown, v->voice_errors,
            v->voice_flushes, v->voice_accepted, v->voice_rejected, v->voice_error, v->buzzer_error);
        if (v->voice_last_admission_valid)
            ESP_LOGI(TAG, "INPUT VC02 LastCommand=%" PRIu32 " FrameID=0x%02x Admission=%u",
                v->voice_last_identifier, (unsigned)v->voice_last_id, (unsigned)v->voice_last_admission);
        if (v->voice_frame_seen && v->voice_last_frame_us >= 0 &&
            system->timestamp_us >= v->voice_last_frame_us)
            ESP_LOGI(TAG, "INPUT VC02 LastFrameAge=%" PRIu64 "us",
                (uint64_t)(system->timestamp_us - v->voice_last_frame_us));
        else ESP_LOGI(TAG, "INPUT VC02 LastFrameAge=N/A");
    } else ESP_LOGI(TAG, "INPUT EC11/VC02/Buzzer=N/A");
#endif
#if HC_DIAG_COMMUNICATION_ENABLED
    ESP_LOGI(TAG, "COMM ESP-NOW=%s Metrics=%s ProgressFault=%s", status_name(m->communication_status),
             !m->communication_metrics_valid ? "N/A" : m->communication_metrics_stale ? "STALE" : "VALID",
             !m->communication_progress_valid ? "N/A" : m->communication_progress_failed ? "YES" : "NO");
    if (m->communication_metrics_valid) {
        const hc_communication_metrics_t *v = &m->communication_metrics;
        ESP_LOGI(TAG, "COMM Age=%" PRIu64 "us ServiceMax=%" PRIu64 "us TXQueue=%u/%u HWM=%u Drops=%" PRIu64
                 " Discarded=%" PRIu64,
                 m->communication_age_us, v->max_service_us, (unsigned)v->tx_occupancy,
                 (unsigned)v->tx_capacity, (unsigned)v->tx_high_water, v->tx_queue_drops, v->tx_discarded);
        if (v->transport_valid) {
            ESP_LOGI(TAG, "COMM RadioState=%u InitStage=%u LastError=%" PRId32 " CleanupError=%" PRId32 " CleanupComplete=%u",
                     (unsigned)v->radio_state, (unsigned)v->failed_stage, v->last_error,
                     v->cleanup_error, (unsigned)v->cleanup_complete);
            if (v->radio_config_valid)
                ESP_LOGI(TAG, "COMM Channel=%u BW=%uMHz PowerSaveDisabled=%u EncryptedPeers=%u Version=%" PRIu32,
                         (unsigned)v->channel, (unsigned)v->bandwidth_mhz, (unsigned)v->power_save_disabled,
                         (unsigned)v->encrypted_peers, v->version);
            else ESP_LOGI(TAG, "COMM RadioConfig=N/A");
            ESP_LOGI(TAG, "COMM RX callbacks=%" PRIu64 " enqueued=%" PRIu64 " invalid=%" PRIu64
                     " rejected=%" PRIu64 " drops=%" PRIu64 " unhandled=%" PRIu64 " Queue=%u/%u HWM=%u",
                     v->rx_callbacks, v->rx_enqueued, v->rx_invalid, v->rx_rejected, v->rx_drops,
                     v->rx_unhandled, (unsigned)v->rx_occupancy, (unsigned)v->rx_capacity, (unsigned)v->rx_high_water);
            ESP_LOGI(TAG, "COMM TX submitted=%" PRIu64 " MACsuccess=%" PRIu64 " MACfail=%" PRIu64
                     " SDKerrors=%" PRIu64 " timeout=%" PRIu64 " unexpected=%" PRIu64 " late=%" PRIu64
                     " submissionRejected=%" PRIu64 " completions=%" PRIu64 " locked=%u pending=%u",
                     v->tx_submitted, v->tx_mac_success, v->tx_mac_fail, v->tx_sdk_errors, v->tx_timeouts,
                     v->tx_unexpected_callbacks, v->tx_late_callbacks, v->tx_submission_rejected,
                     v->tx_completions, (unsigned)v->tx_locked, (unsigned)v->tx_in_flight);
            if (v->tx_latency_valid)
                ESP_LOGI(TAG, "COMM TX callback last=%" PRIu64 "us max=%" PRIu64 "us", v->last_tx_latency_us, v->max_tx_latency_us);
            else ESP_LOGI(TAG, "COMM TX callback=N/A");
            if (v->init_heap_valid)
                ESP_LOGI(TAG, "COMM Init heap internal=%" PRIu32 "/%" PRIu32 " B DMA=%" PRIu32 "/%" PRIu32 " B",
                         v->internal_before, v->internal_after_init, v->dma_before, v->dma_after_init);
            else ESP_LOGI(TAG, "COMM Init heap=N/A");
        } else ESP_LOGI(TAG, "COMM Radio metrics=N/A");
        static const char *const peer_state[] = {"UNKNOWN", "ONLINE", "STALE", "OFFLINE"};
        for (unsigned i = 0; i < v->peer_count && i < HC_COMM_PEER_METRIC_MAX; ++i) {
            const hc_communication_peer_metrics_t *peer = &v->peers[i];
            const unsigned state = peer->availability;
            ESP_LOGI(TAG, "COMM Peer[%u] DeviceID=%" PRIu64 " Availability=%s Session=%s",
                     i, peer->device_id, state < 4 ? peer_state[state] : "UNKNOWN",
                     peer->session_current ? "CURRENT" : "NONE");
        }
    }
#endif
#if HC_DIAG_IPC_ENABLED
    ESP_LOGI(TAG, "IPC RenderMailbox=%s RenderSnapshot=%s",
             m->render_valid ? "VALID" : "N/A", m->render_metrics_valid ? "VALID" : "N/A");
#endif
}
#endif

/* Absolute monotonic deadlines also constrain event draining. */
#if HC_DIAG_ENCODER_COMMANDS_ENABLED
static const char *event_mode(unsigned n)
{
    static const char *const names[] = {"BRIGHTNESS", "ANIMATION", "PARAMETER"};
    return n < sizeof(names)/sizeof(names[0]) ? names[n] : "UNKNOWN";
}
static const char *event_source(unsigned n)
{
    static const char *const names[] = {"EC11", "VC02", "ESPNOW", "UNKNOWN"};
    return n < sizeof(names)/sizeof(names[0]) ? names[n] : "UNKNOWN";
}
static const char *event_operation(unsigned n)
{
    static const char *const names[] = {"NONE", "POWER_TOGGLE", "ADJUST_BRIGHTNESS", "POWER_ON",
        "POWER_OFF", "SELECT_ANIMATION", "NEXT_ANIMATION", "PREVIOUS_ANIMATION",
        "ADJUST_ANIMATION_PARAMETER", "SET_ANIMATION_PARAMETER", "SET_BRIGHTNESS",
        "STEP_BRIGHTNESS", "ADJUST_PRIMARY_PARAMETER", "SET_PRIMARY_PARAMETER_LIMIT", "OTA_START"};
    return n < sizeof(names)/sizeof(names[0]) ? names[n] : "UNKNOWN";
}
static const char *event_result(unsigned n)
{
    static const char *const names[] = {"ACCEPTED", "EXECUTED", "BUSY", "REJECTED",
        "SAFETY_BLOCKED", "UNSUPPORTED", "NO_CHANGE", "NOT_READY", "INVALID_ARGUMENT",
        "INVALID_STATE", "EXPIRED", "FAULT_BLOCKED", "INTERRUPTED", "FAILED"};
    return n < sizeof(names)/sizeof(names[0]) ? names[n] : "UNKNOWN";
}
static const char *event_state(unsigned n)
{
    static const char *const names[] = {"UNKNOWN", "BOOT", "STANDBY", "STARTING", "ACTIVE",
        "STOPPING", "EMERGENCY", "FAULT"};
    return n < sizeof(names)/sizeof(names[0]) ? names[n] : "UNKNOWN";
}
static const char *event_phase(unsigned n)
{
    static const char *const names[] = {"IDLE", "ON_GATE_GUARD", "ON_OE_GUARD", "ON_VISUAL",
        "ON_USER_ENDPOINT", "OFF_DRAIN", "OFF_VISUAL", "OFF_BLACK_ENDPOINT", "OFF_GATE_GUARD"};
    return n < sizeof(names)/sizeof(names[0]) ? names[n] : "UNKNOWN";
}
static const char *event_output(hc_power_output_t v)
{
    return v == HC_POWER_OUTPUT_LOW ? "LOW" : v == HC_POWER_OUTPUT_HIGH ? "HIGH" : "N/A";
}
static const char *event_effect(uint16_t id)
{
    const hc_animation_descriptor_t *d;
    return hc_animation_registry_find(id, &d) == ESP_OK ? d->name : "UNKNOWN";
}
static void report_event(const hc_event_diag_t *e)
{
    const int64_t t = e->timestamp_us;
    switch (e->kind) {
    case HC_EVENT_BUTTON: {
        const uint8_t b = e->data.button.bits;
        ESP_LOGI("HC_INPUT", "t=%" PRId64 "us EC11%s%s%s%s%s Mode=%s Active=%u", t,
            b & HC_ENCODER_BUTTON_PRESS ? " PRESS" : "", b & HC_ENCODER_BUTTON_RELEASE ? " RELEASE" : "",
            b & HC_ENCODER_POWER_TOGGLE ? " LONG_PRESS" : "", b & HC_ENCODER_SINGLE_CLICK ? " SINGLE_CLICK" : "",
            b & HC_ENCODER_DOUBLE_CLICK ? " DOUBLE_CLICK" : "", event_mode(e->data.button.mode), (unsigned)e->data.button.active);
        break;
    }
    case HC_EVENT_ROTATION:
        ESP_LOGI("HC_INPUT", "t=%" PRId64 "us EC11 Step=%+d Mode=%s %s", t, (int)e->data.rotation.steps,
            event_mode(e->data.rotation.mode), e->data.rotation.eligible ? "COMMAND" : "IGNORED (inactive/stale)");
        break;
    case HC_EVENT_MODE:
        ESP_LOGI("HC_INPUT", "t=%" PRId64 "us Mode %s -> %s%s", t, event_mode(e->data.mode.before),
            event_mode(e->data.mode.after), e->data.mode.audible ? "" : " (silent reset)");
        break;
    case HC_EVENT_ADMISSION:
    case HC_EVENT_COMPLETION: {
        char args[72] = "";
        if (!e->data.command.args_valid) {
            (void)snprintf(args, sizeof(args), " Args=N/A");
        } else switch (e->data.command.operation) {
        case HC_COMMAND_OP_ADJUST_BRIGHTNESS:
        case HC_COMMAND_OP_SET_BRIGHTNESS:
            (void)snprintf(args, sizeof(args), " Raw=%" PRId32, e->data.command.value); break;
        case HC_COMMAND_OP_STEP_BRIGHTNESS:
        case HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER:
            (void)snprintf(args, sizeof(args), " Steps=%+" PRId32, e->data.command.value); break;
        case HC_COMMAND_OP_SELECT_ANIMATION:
            (void)snprintf(args, sizeof(args), " Effect=0x%04x", (unsigned)e->data.command.animation); break;
        case HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER:
        case HC_COMMAND_OP_SET_ANIMATION_PARAMETER:
            (void)snprintf(args, sizeof(args), " Effect=0x%04x Parameter=%u %s=%" PRId32,
                (unsigned)e->data.command.animation, (unsigned)e->data.command.parameter,
                e->data.command.operation == HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER ? "Steps" : "Value",
                e->data.command.value); break;
        case HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT:
            (void)snprintf(args, sizeof(args), " Limit=%s",
                e->data.command.value == HC_COMMAND_LIMIT_MIN ? "MIN" : "MAX"); break;
        default: break;
        }
        ESP_LOGI("HC_CMD", "t=%" PRId64 "us %s ID=%" PRIu32 " %s %s%s Result=%s",
            t, e->kind == HC_EVENT_ADMISSION ? "ADMISSION" : "COMPLETION", e->data.command.id,
            event_source(e->data.command.source), event_operation(e->data.command.operation), args,
            event_result(e->data.command.result));
        break;
    }
    case HC_EVENT_SETTINGS: {
        const hc_animation_descriptor_t *d;
        const hc_animation_parameter_descriptor_t *p = NULL;
        if (hc_animation_registry_find(e->data.settings.after_effect, &d) == ESP_OK && d->parameter_count == 1U)
            p = d->parameters;
        if (e->data.settings.before_effect != e->data.settings.after_effect)
            ESP_LOGI("HC_CMD", "t=%" PRId64 "us %s ID=%" PRIu32 " DesiredRev=%" PRIu64 " Effect %s -> %s | %s=%" PRId32 " %s Brightness=%u",
                t, event_source(e->data.settings.source), e->data.settings.id, e->data.settings.revision,
                event_effect(e->data.settings.before_effect), event_effect(e->data.settings.after_effect),
                p ? p->name : "Parameter", e->data.settings.after_parameter, p ? p->units : "",
                (unsigned)e->data.settings.after_brightness);
        else if (e->data.settings.before_brightness != e->data.settings.after_brightness)
            ESP_LOGI("HC_CMD", "t=%" PRId64 "us %s ID=%" PRIu32 " DesiredRev=%" PRIu64 " Brightness %u -> %u (raw)",
                t, event_source(e->data.settings.source), e->data.settings.id, e->data.settings.revision,
                (unsigned)e->data.settings.before_brightness, (unsigned)e->data.settings.after_brightness);
        else
            ESP_LOGI("HC_CMD", "t=%" PRId64 "us %s ID=%" PRIu32 " DesiredRev=%" PRIu64 " %s | %s %" PRId32 " -> %" PRId32 " %s",
                t, event_source(e->data.settings.source), e->data.settings.id, e->data.settings.revision,
                event_effect(e->data.settings.after_effect), p ? p->name : "Parameter",
                e->data.settings.before_parameter, e->data.settings.after_parameter, p ? p->units : "");
        break;
    }
    case HC_EVENT_POWER:
        ESP_LOGI("HC_POWER", "t=%" PRId64 "us %s -> %s Phase=%s Gate=%s /OE=%s (commanded) TX=%s Faults=0x%08" PRIx32,
            t, event_state(e->data.power.before), event_state(e->data.power.after), event_phase(e->data.power.phase),
            event_output(e->data.power.gate), event_output(e->data.power.oe),
            e->data.power.tx_allowed ? "PERMITTED" : "LOCKED", e->data.power.faults);
        break;
    case HC_EVENT_PRESENTATION:
        ESP_LOGI("HC_RENDER", "t=%" PRId64 "us SettingsRev=%" PRIu64 " CONFIRMED (DMA) Brightness=%u Effect=%s Parameter=%" PRId32,
            t, e->data.presentation.revision, (unsigned)e->data.presentation.brightness,
            event_effect(e->data.presentation.effect), e->data.presentation.parameter);
        break;
    case HC_EVENT_AUDIO: {
        static const char *const names[] = {"NONE", "ROTATION", "LIMIT", "ACTIVE", "STANDBY"};
        const unsigned n = e->data.audio.event;
        ESP_LOGI("HC_INPUT", "t=%" PRId64 "us Feedback=%s Request=%s", t,
            n < sizeof(names)/sizeof(names[0]) ? names[n] : "UNKNOWN", e->data.audio.accepted ? "ACCEPTED" : "DROPPED");
        break;
    }
    }
}

/* Limit each batch so even sustained input cannot starve the periodic sample.
 * UART formatting runs only in the lowest-priority existing Monitor task. */
static bool drain_events(uint64_t deadline)
{
    static uint32_t last_dropped;
    for (unsigned i = 0; i < 8U; ++i) {
        if ((uint64_t)esp_timer_get_time() >= deadline) return false;
        hc_event_diag_t event;
        uint32_t dropped = last_dropped;
        const bool got = hc_event_diag_take(&event, &dropped);
        if (dropped != last_dropped) {
            ESP_LOGW(TAG, "EncoderCommands dropped=%" PRIu32 " (total)", dropped);
            last_dropped = dropped;
        }
        if (!got) return false;
        report_event(&event);
    }
    return true;
}
#endif

static void wait_until(uint64_t deadline)
{
    for (;;) {
        const uint64_t now = (uint64_t)esp_timer_get_time();
        if (now >= deadline) return;
#if HC_DIAG_ENCODER_COMMANDS_ENABLED
        if (drain_events(deadline)) {
            vTaskDelay(1U);
            continue;
        }
        const uint64_t after = (uint64_t)esp_timer_get_time();
        if (after >= deadline) return;
        const uint64_t remaining = deadline - after;
#else
        const uint64_t remaining = deadline - now;
#endif
        uint64_t ticks = remaining / HC_TICK_US + (remaining % HC_TICK_US != 0U);
        if (ticks >= portMAX_DELAY) ticks = portMAX_DELAY - 1U;
#if HC_DIAG_ENCODER_COMMANDS_ENABLED
        uint32_t notification;
        (void)xTaskNotifyWaitIndexed(HC_NOTIFY_INDEX, 0U, UINT32_MAX, &notification, (TickType_t)ticks);
#else
        vTaskDelay((TickType_t)ticks);
#endif
    }
}

void hc_system_monitor_run(void)
{
    /* Bootstrap published the terminal decision before releasing this task.
     * Never fabricate boot fields if the first synchronized copy fails. */
    bool loaded = false, announced = false, error_logged = false;
    uint64_t sample_count = 0, missed = 0, errors = 0, previous_start = 0, max_collect = 0;
    uint64_t next_due = (uint64_t)esp_timer_get_time();
#if HC_DIAG_UART_REPORT_ENABLED && HC_SYS_MONITOR_PROFILING
    uint64_t previous_report = 0, max_report = 0;
    bool previous_report_valid = false;
#endif
    for (;;) {
        wait_until(next_due);
        const uint64_t start = (uint64_t)esp_timer_get_time();
        const uint64_t late_slots = (start - next_due) / HC_PERIOD_US;
        missed += late_slots;
        next_due += (late_slots + 1U) * HC_PERIOD_US;
        if (!loaded) loaded = hc_snapshots_get_system(&s_work);
        if (loaded) {
            hc_monitor_metrics_t *m = &s_work.monitor;
            *m = (hc_monitor_metrics_t){0};
            m->valid = true;
            m->sample_count = ++sample_count;
            m->missed_samples = missed;
            m->publication_errors = errors;
            m->sample_interval_us = previous_start == 0U ? 0U : start - previous_start;
            previous_start = start;
            m->uptime_us = start;
            m->reset_reason = (int32_t)esp_reset_reason();
            collect_cpu(0, &m->cpu[0]);
            collect_cpu(1, &m->cpu[1]);
            collect_heap(&m->internal_heap, HC_INTERNAL_CAPS);
            collect_heap(&m->dma_heap, HC_DMA_CAPS);
            for (hc_task_id_t id = HC_TASK_SAFETY; id < HC_TASK_COUNT; ++id)
                collect_task(id, &m->tasks[id]);
            collect_subsystems(m);
            /* Collection completed; publication and UART formatting are not
             * prerequisites for owner progress. */
            (void)hc_tasks_progress_complete(HC_TASK_MONITOR);
            /* This sample is visible only after successful publication. */
            if (m->tasks[HC_TASK_MONITOR].operational) {
                m->tasks[HC_TASK_MONITOR].subsystem_status = HC_SUBSYSTEM_READY;
            }
#if HC_DIAG_UART_REPORT_ENABLED && HC_SYS_MONITOR_PROFILING
            m->previous_report_valid = previous_report_valid;
            m->previous_report_us = previous_report;
            m->max_report_us = max_report;
#endif
            const uint64_t end = (uint64_t)esp_timer_get_time();
            m->collection_us = end - start;
            if (m->collection_us > max_collect) max_collect = m->collection_us;
            m->max_collection_us = max_collect;
            s_work.timestamp_us = (int64_t)end;
            s_work.monitor_status = HC_SUBSYSTEM_READY;
            /* No changes to the bootstrap foundation/GPIO/LED decisions. */
            if (hc_snapshots_publish_system(&s_work)) {
                error_logged = false;
                if (!announced) {
                    announced = hc_tasks_mark_monitor_ready();
                    if (announced) ESP_LOGI(TAG, "System Monitor READY (first sample published)");
                    else ESP_LOGE(TAG, "System Monitor registry READY update FAILED");
                }
                report_stack_transitions(m);
#if HC_DIAG_UART_REPORT_ENABLED
#if HC_SYS_MONITOR_PROFILING
                const uint64_t report_start = (uint64_t)esp_timer_get_time();
#endif
                report(&s_work);
#if HC_SYS_MONITOR_PROFILING
                previous_report = (uint64_t)esp_timer_get_time() - report_start;
                previous_report_valid = true;
                if (previous_report > max_report) max_report = previous_report;
#endif
#endif
            } else {
                ++errors;
                if (!error_logged) ESP_LOGE(TAG, "System Snapshot publication FAILED");
                error_logged = true;
            }
        } else {
            ++errors;
            if (!error_logged) ESP_LOGE(TAG, "Initial System Snapshot unavailable");
            error_logged = true;
        }
        const uint64_t now = (uint64_t)esp_timer_get_time();
        if (now >= next_due) {
            const uint64_t skipped = (now - next_due) / HC_PERIOD_US + 1U;
            missed += skipped;
            next_due += skipped * HC_PERIOD_US;
        }
    }
}

#else
void hc_system_monitor_init_memory_before(void) {}
void hc_system_monitor_init_memory_after(hc_system_snapshot_t *system) { (void)system; }
void hc_system_monitor_run(void) {} /* Not called when Monitor is disabled. */
#endif
