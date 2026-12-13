#include "hc_power.h"

#include <stddef.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "board_config.h"
#include "power_config.h"
#include "hc_emergency.h"
#include "hc_tasks.h"

static bool control_owner(void)
{
    const TaskHandle_t owner = hc_tasks_get_notification_handle(HC_TASK_CONTROL);
    return owner && xTaskGetCurrentTaskHandle() == owner;
}

/* Return -1 for invalid/regressed timestamps; subtraction cannot overflow. */
static int64_t elapsed(int64_t now, int64_t since)
{
    return since >= 0 && now >= since ? now - since : -1;
}

static void fault(hc_control_state_t *c, uint32_t flags)
{
    c->power.faults |= flags;
    c->power.start_blockers |= HC_POWER_BLOCK_OUTPUT_FAULT;
    c->power_status = HC_SUBSYSTEM_FAILED;
}

/* Revision changes are owner-local before any optional publication. */
static void changed(hc_control_state_t *c, int64_t now)
{
    if (c->revision != UINT32_MAX) ++c->revision;
    if (c->measurement_context.power_context_revision != UINT64_MAX)
        ++c->measurement_context.power_context_revision;
    if (now >= c->timestamp_us) c->timestamp_us = now;
}

void hc_power_init(hc_power_runtime_t *r, hc_control_state_t *c, bool revoked)
{
    if (!r || !c || !control_owner()) return;
    *r = (hc_power_runtime_t){.last_service_us = -1,
        .context_enabled = c->measurement_context.valid};
    /* RELEASE requires both inactive commands accepted by app_main. */
    c->power = (hc_power_snapshot_t){
        .phase = HC_POWER_PHASE_IDLE,
        .gate = HC_POWER_OUTPUT_LOW, .oe = HC_POWER_OUTPUT_HIGH,
        .start_blockers = HC_POWER_BLOCK_RENDER_BACKEND,
        .phase_started_us = c->timestamp_us,
    };
    c->power_status = HC_SUBSYSTEM_DEGRADED; /* ON unavailable, protective OFF ready. */
    if (!revoked) fault(c, HC_POWER_FAULT_ADMISSION);
}

static void report_faults(hc_power_runtime_t *r, hc_control_state_t *c)
{
    const uint32_t added = c->power.faults & ~r->reported_faults;
    if (!added) return;
    const hc_shutdown_record_t *s = &r->shutdown;
    const int32_t error = s->oe_attempted && s->oe_error != ESP_OK ? s->oe_error :
        s->gate_attempted && s->gate_error != ESP_OK ? s->gate_error :
        (added & HC_POWER_FAULT_DEADLINE) ? ESP_ERR_TIMEOUT : ESP_ERR_INVALID_STATE;
    if (hc_power_fault_publish(added, error)) r->reported_faults |= added;
}

static void publish_shutdown(hc_power_runtime_t *r, hc_control_state_t *c)
{
    r->shutdown.faults = c->power.faults;
    report_faults(r, c);
    (void)hc_shutdown_record_publish(&r->shutdown);
}

static void finish_off(hc_power_runtime_t *r, hc_control_state_t *c, int64_t now,
                       bool already_inactive)
{
    hc_shutdown_record_t *s = &r->shutdown;
    s->complete = true;
    s->completed_us = now;
    s->already_inactive = already_inactive;
    c->power.phase = HC_POWER_PHASE_IDLE;
    c->power.phase_started_us = now;
    const bool inactive = c->power.gate == HC_POWER_OUTPUT_LOW &&
                          c->power.oe == HC_POWER_OUTPUT_HIGH;
    c->standby = inactive && !c->power.faults;
    c->measurement_context.valid = r->context_enabled && c->standby;
    c->measurement_context.power_state = c->standby ? HC_CONTEXT_STANDBY : HC_CONTEXT_FAULT;
    c->measurement_context.presentation_valid = false;
    c->measurement_context.settings_pending = false;
    if (c->standby && !already_inactive && c->measurement_context.power_completion_revision != UINT64_MAX)
        ++c->measurement_context.power_completion_revision;
    if (!c->standby) {
        c->power_status = HC_SUBSYSTEM_FAILED;
        c->control_status = HC_SUBSYSTEM_FAILED;
    }
    changed(c, now);
    publish_shutdown(r, c);
}

/* Shared final OFF action. Emergency bypasses visual/drain/black waits.
 * The future normal OFF endpoint reuses this guard and final command. */
static void gate_off(hc_power_runtime_t *r, hc_control_state_t *c)
{
    hc_shutdown_record_t *s = &r->shutdown;
    const int64_t before = esp_timer_get_time();
    s->gate_attempted = true;
    s->gate_command_us = before;
    if (c->power.phase == HC_POWER_PHASE_OFF_GATE_GUARD) {
        const int64_t guard = elapsed(before, c->power.phase_started_us);
        if (guard < HC_POWER_GATE_OFF_MIN_US) fault(c, HC_POWER_FAULT_CLOCK);
        else if (guard > HC_POWER_GATE_OFF_MAX_US) fault(c, HC_POWER_FAULT_DEADLINE);
    }
    if (s->generation) {
        const int64_t age = elapsed(before, s->accepted_us);
        if (age < 0) fault(c, HC_POWER_FAULT_CLOCK);
        else if (age > HC_POWER_EMERGENCY_MAX_US) fault(c, HC_POWER_FAULT_DEADLINE);
    }
    s->gate_error = gpio_set_level(HC_GPIO_MOSFET_GATE, HC_MOSFET_INACTIVE_LEVEL);
    c->power.gate = s->gate_error == ESP_OK ? HC_POWER_OUTPUT_LOW : HC_POWER_OUTPUT_UNKNOWN;
    if (s->gate_error != ESP_OK) {
        fault(c, HC_POWER_FAULT_GATE);
        /* Independently attempt /OE even if the earlier command succeeded. */
        s->oe_retry_attempted = true;
        s->oe_retry_error = gpio_set_level(HC_GPIO_LEVEL_SHIFTER_OE, HC_LEVEL_SHIFTER_INACTIVE_LEVEL);
        c->power.oe = s->oe_retry_error == ESP_OK ? HC_POWER_OUTPUT_HIGH : HC_POWER_OUTPUT_UNKNOWN;
        if (s->oe_retry_error != ESP_OK) fault(c, HC_POWER_FAULT_OE);
    }
    const int64_t after = esp_timer_get_time();
    if (elapsed(after, before) < 0) fault(c, HC_POWER_FAULT_CLOCK);
    finish_off(r, c, after, false);
}

static void begin_off(hc_power_runtime_t *r, hc_control_state_t *c,
                      const hc_emergency_state_t *e, int64_t now)
{
    hc_shutdown_record_t *s = &r->shutdown;
    *s = (hc_shutdown_record_t){
        .valid = true, .generation = e && e->latched ? e->generation : 0,
        .accepted_us = e && e->latched ? e->timestamp_us : -1,
        .started_us = now, .oe_command_us = -1, .gate_command_us = -1,
        .completed_us = -1,
    };
    if (!hc_tx_admission_revoke()) fault(c, HC_POWER_FAULT_ADMISSION);
    if (s->generation) c->power.start_blockers |= HC_POWER_BLOCK_EMERGENCY;

    /* Confirmed inactive STANDBY needs no redundant GPIO commands. */
    if (c->standby && c->power.phase == HC_POWER_PHASE_IDLE &&
        c->power.gate == HC_POWER_OUTPUT_LOW && c->power.oe == HC_POWER_OUTPUT_HIGH &&
        !c->power.faults) {
        finish_off(r, c, now, true);
        return;
    }

    const bool reuse_guard = c->power.phase == HC_POWER_PHASE_OFF_GATE_GUARD &&
                             c->power.oe == HC_POWER_OUTPUT_HIGH;
    c->standby = false;
    c->measurement_context.power_state = HC_CONTEXT_EMERGENCY;
    c->measurement_context.presentation_valid = false;
    c->measurement_context.valid = r->context_enabled;
    if (!reuse_guard) {
        s->oe_attempted = true;
        s->oe_command_us = esp_timer_get_time();
        if (s->generation) {
            const int64_t age = elapsed(s->oe_command_us, s->accepted_us);
            if (age < 0) fault(c, HC_POWER_FAULT_CLOCK);
            else if (age > HC_POWER_EMERGENCY_OE_MAX_US) fault(c, HC_POWER_FAULT_DEADLINE);
        }
        s->oe_error = gpio_set_level(HC_GPIO_LEVEL_SHIFTER_OE, HC_LEVEL_SHIFTER_INACTIVE_LEVEL);
        c->power.oe = s->oe_error == ESP_OK ? HC_POWER_OUTPUT_HIGH : HC_POWER_OUTPUT_UNKNOWN;
        c->power.phase_started_us = esp_timer_get_time(); /* guard starts after success */
        if (elapsed(c->power.phase_started_us, s->oe_command_us) < 0)
            fault(c, HC_POWER_FAULT_CLOCK);
        if (s->oe_error != ESP_OK) fault(c, HC_POWER_FAULT_OE);
    }
    if (c->power.oe != HC_POWER_OUTPUT_HIGH || (c->power.faults & HC_POWER_FAULT_CLOCK)) {
        gate_off(r, c); /* OE failure/invalid clock: best effort immediately. */
        return;
    }
    c->power.phase = HC_POWER_PHASE_OFF_GATE_GUARD;
    changed(c, now);
    publish_shutdown(r, c);
}

bool hc_power_service(hc_power_runtime_t *r, hc_control_state_t *c)
{
    if (!r || !c || !control_owner()) return false;
    const int64_t now = esp_timer_get_time();
    const uint32_t revision = c->revision;
    const uint32_t old_faults = c->power.faults;
    if (hc_tasks_progress_failed(HC_TASK_CONTROL, HC_TASK_SAFETY))
        fault(c, HC_POWER_FAULT_SAFETY_PROGRESS);
    if (hc_tasks_progress_failed(HC_TASK_CONTROL, HC_TASK_CONTROL))
        fault(c, HC_POWER_FAULT_CONTROL_PROGRESS);
    if (now < 0 || (r->last_service_us >= 0 && now < r->last_service_us))
        fault(c, HC_POWER_FAULT_CLOCK);
    else r->last_service_us = now;

    hc_emergency_state_t e;
    const bool valid = hc_emergency_get(&e);
    if (!valid) fault(c, HC_POWER_FAULT_LATCH);
    if (!r->shutdown.valid && ((!valid || e.latched) || c->power.faults))
        begin_off(r, c, valid ? &e : NULL, now);
    else if (r->shutdown.valid && valid && e.latched && !r->shutdown.generation) {
        /* Local F3 can cause shutdown before Safety accepts the latch.
         * Attach the same record; never restart the off guard. */
        r->shutdown.generation = e.generation;
        r->shutdown.accepted_us = e.timestamp_us;
        c->power.start_blockers |= HC_POWER_BLOCK_EMERGENCY;
        changed(c, now);
        /* Bind the earlier result to the newly accepted emergency without
         * overwriting the completed command outcomes. */
        (void)hc_shutdown_record_publish(&r->shutdown);
    }
    if (r->shutdown.valid && !r->shutdown.complete) {
        const int64_t check = esp_timer_get_time();
        const int64_t guard = elapsed(check, c->power.phase_started_us);
        if (guard < 0) fault(c, HC_POWER_FAULT_CLOCK);
        else if (guard > HC_POWER_GATE_OFF_MAX_US) fault(c, HC_POWER_FAULT_DEADLINE);
        if (guard >= HC_POWER_GATE_OFF_MIN_US || (c->power.faults & HC_POWER_FAULT_CLOCK))
            gate_off(r, c);
    }
    if (old_faults != c->power.faults) {
        if (r->shutdown.complete && c->standby) {
            /* A later fault cannot rewrite the already completed shutdown. */
            c->standby = false;
            c->measurement_context.valid = false;
            c->measurement_context.power_state = HC_CONTEXT_FAULT;
            c->control_status = HC_SUBSYSTEM_FAILED;
            changed(c, now);
        }
        if (c->revision == revision) changed(c, now);
        report_faults(r, c);
    }
    return c->revision != revision;
}
