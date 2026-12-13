#include "hc_power.h"

#include <stddef.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "board_config.h"
#include "power_config.h"
#include "hc_emergency.h"
#include "hc_tasks.h"
#if !HC_DIAG_ACTIVE_PROFILE
#include "hc_snapshots.h"
#include "animation_registry.h"
#include "task_config.h"
#endif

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
    c->power_status = HC_SUBSYSTEM_DEGRADED; /* Functional start guards checked after RELEASE. */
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
    const bool ordinary = r->normal_off;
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
    if (!ordinary || c->power.faults) publish_shutdown(r, c);
    /* Normal OFF must not overwrite the retained last Emergency Record. */
    if (ordinary && !c->power.faults) r->shutdown.valid = false;
    r->normal_off = false;
}

/* Shared final OFF action. Emergency bypasses visual/drain/black waits.
 * Normal OFF reuses the same guard and final command. */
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
                      const hc_emergency_state_t *e, int64_t now, bool ordinary)
{
    r->normal_off = ordinary;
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
    c->measurement_context.power_state = ordinary ? HC_CONTEXT_STOPPING : HC_CONTEXT_EMERGENCY;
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
    if (!ordinary || c->power.faults) {
        r->normal_off = false;
        c->measurement_context.power_state = HC_CONTEXT_EMERGENCY;
        publish_shutdown(r, c);
    }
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
    const bool protective = !valid || e.latched || c->power.faults;
    if (protective && (!r->shutdown.valid ||
        (valid && e.latched && r->shutdown.generation &&
         r->shutdown.generation != e.generation))) {
        begin_off(r, c, valid ? &e : NULL, now, false);
    } else if (protective && r->normal_off && r->shutdown.valid && !r->shutdown.complete) {
        /* Trip/fault during the ordinary 10 ms guard: preserve the already
         * accepted inactive /OE command and the remaining minimum guard. */
        r->normal_off = false;
        c->measurement_context.power_state = HC_CONTEXT_EMERGENCY;
        if (valid && e.latched) {
            r->shutdown.generation = e.generation;
            r->shutdown.accepted_us = e.timestamp_us;
            c->power.start_blockers |= HC_POWER_BLOCK_EMERGENCY;
        }
        changed(c, now);
        publish_shutdown(r, c);
    } else if (r->shutdown.valid && valid && e.latched && !r->shutdown.generation) {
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
#if !HC_DIAG_ACTIVE_PROFILE
        if (r->normal_off && elapsed(check, r->transition_started_us) > HC_POWER_TRANSITION_MAX_US)
            fault(c, HC_POWER_FAULT_DEADLINE);
#endif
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

#if !HC_DIAG_ACTIVE_PROFILE
static bool render_fresh(const hc_render_snapshot_t *render, int64_t now)
{
    return render && render->valid && render->timestamp_us >= 0 &&
        now >= render->timestamp_us && now - render->timestamp_us < HC_RENDER_PROGRESS_TIMEOUT_US &&
        render->transport_status == HC_SUBSYSTEM_READY && !render->fault_count &&
        !render->quarantine_count;
}

static bool quiescent(const hc_render_snapshot_t *render, int64_t now)
{
    return render_fresh(render, now) && render->buffer_count &&
        render->free_count == render->buffer_count && !render->ready_count &&
        !render->outstanding_count && !render->tx_permission && !render->mandatory_completion.valid;
}

static bool input_available(int64_t now)
{
    hc_input_metrics_t input;
    return hc_tasks_get_input_metrics(&input) && input.valid &&
        (input.encoder_available || input.voice_available) &&
        input.timestamp_us >= 0 && now >= input.timestamp_us &&
        now - input.timestamp_us < HC_INPUT_PROGRESS_TIMEOUT_US;
}

static void state_changed(hc_control_state_t *c, int64_t now)
{
    if (c->revision != UINT32_MAX) ++c->revision;
    if (now >= c->timestamp_us) c->timestamp_us = now;
}

bool hc_power_update_readiness(hc_power_runtime_t *r, hc_control_state_t *c,
    const hc_render_snapshot_t *render)
{
    if (!r || !c || !control_owner() || !r->context_enabled || c->power.faults ||
        c->control_status == HC_SUBSYSTEM_FAILED) return false;
    const int64_t now = esp_timer_get_time();
    hc_emergency_state_t e;
    if (!hc_emergency_get(&e)) return false;
    uint32_t blockers = e.latched ? HC_POWER_BLOCK_EMERGENCY : 0U;
    if (!c->settings_valid || !render_fresh(render, now)) blockers |= HC_POWER_BLOCK_RENDER_BACKEND;
    if (!hc_tasks_mandatory_progress_ready()) blockers |= HC_POWER_BLOCK_TASKS;
    if (!input_available(now)) blockers |= HC_POWER_BLOCK_INPUT;
    if (c->standby && !quiescent(render, now)) blockers |= HC_POWER_BLOCK_TRANSPORT;
    /* A stale mandatory endpoint from an interrupted transition must be
     * consumed before recovery or a new ordinary start can be authorized. */
    if (c->standby && render && render->mandatory_completion.valid &&
        !hc_tx_admission_allowed())
        (void)hc_snapshots_ack_render_completion(render->mandatory_completion.frame_id);
    const hc_subsystem_status_t status = (blockers & ~HC_POWER_BLOCK_EMERGENCY) ?
        HC_SUBSYSTEM_DEGRADED : HC_SUBSYSTEM_READY;
    if (blockers == c->power.start_blockers && c->power_status == status &&
        c->control_status == status) return false;
    c->power.start_blockers = blockers;
    c->power_status = c->control_status = status;
    state_changed(c, now);
    return true;
}

bool hc_power_recovery_ready(const hc_power_runtime_t *r, const hc_control_state_t *c,
    const hc_render_snapshot_t *render)
{
    const int64_t now = esp_timer_get_time();
    return r && c && control_owner() && r->context_enabled && c->settings_valid &&
        c->control_status != HC_SUBSYSTEM_FAILED && c->standby && c->measurement_context.valid &&
        c->measurement_context.power_state == HC_CONTEXT_STANDBY &&
        c->power.phase == HC_POWER_PHASE_IDLE && c->power.gate == HC_POWER_OUTPUT_LOW &&
        c->power.oe == HC_POWER_OUTPUT_HIGH && !c->power.faults &&
        !(c->power.start_blockers & ~HC_POWER_BLOCK_EMERGENCY) &&
        hc_tasks_mandatory_progress_ready() && input_available(now) &&
        quiescent(render, now) && !hc_tx_admission_allowed();
}

static bool epoch_live(uint32_t generation, uint64_t epoch)
{
    hc_emergency_state_t e;
    return hc_emergency_get(&e) && !e.latched &&
        e.generation == generation && e.admission_epoch == epoch;
}

static void phase(hc_control_state_t *c, hc_power_phase_t next, int64_t now)
{
    c->power.phase = next;
    c->power.phase_started_us = now;
    changed(c, now);
}

/* All requests share one Control-owned revision sequence. No pointers cross
 * owners; publication is not a TX grant or completion. */
static bool publish_request(hc_power_runtime_t *r, const hc_control_state_t *c,
    hc_render_request_kind_t kind, bool mandatory, uint64_t activation,
    uint32_t generation, uint64_t epoch, int64_t now)
{
    if (now < 0 || !activation || r->request_revision == UINT64_MAX ||
        !hc_tx_admission_allowed() || !epoch_live(generation, epoch)) return false;
    const uint64_t revision = r->request_revision + 1U;
    const hc_render_state_t request = {
        .valid = true, .revision = revision > UINT32_MAX ? UINT32_MAX : (uint32_t)revision,
        .timestamp_us = now, .request_kind = kind, .request_revision = revision,
        .settings_revision = c->desired_settings_revision,
        .power_revision = c->measurement_context.power_context_revision,
        .activation_revision = activation, .emergency_generation = generation,
        .animation_id = c->desired_animation_id, .parameter = c->desired_parameter,
        .brightness = c->desired_brightness, .mandatory = mandatory,
        .renderer_status = HC_SUBSYSTEM_READY, .transport_status = HC_SUBSYSTEM_READY,
    };
    if (!hc_snapshots_publish_render(&request)) return false;
    r->request_revision = revision;
    return epoch_live(generation, epoch) && hc_tx_admission_allowed();
}

void hc_power_fail(hc_power_runtime_t *r, hc_control_state_t *c, uint32_t flags)
{
    if (!r || !c || !flags || !control_owner()) return;
    fault(c, flags);
    state_changed(c, esp_timer_get_time());
    /* Protection runs now, not after a snapshot, queue or ordinary wait. */
    (void)hc_power_service(r, c);
    if (r->shutdown.complete && c->standby) {
        c->standby = false;
        c->measurement_context.valid = false;
        c->measurement_context.power_state = HC_CONTEXT_FAULT;
        c->control_status = HC_SUBSYSTEM_FAILED;
        changed(c, esp_timer_get_time());
    }
    report_faults(r, c);
}

static bool interrupted(hc_power_runtime_t *r, hc_control_state_t *c)
{
    if (epoch_live(r->transition_generation, r->transition_epoch)) return false;
    (void)hc_power_service(r, c);
    return true;
}

static bool transition_publish(hc_power_runtime_t *r, hc_control_state_t *c,
    hc_render_request_kind_t kind, bool mandatory, int64_t now)
{
    if (!publish_request(r, c, kind, mandatory, r->activation_revision,
                         r->transition_generation, r->transition_epoch, now)) {
        if (!interrupted(r, c)) hc_power_fail(r, c, HC_POWER_FAULT_PUBLICATION);
        return false;
    }
    r->endpoint_revision = r->request_revision;
    r->endpoint_power_revision = c->measurement_context.power_context_revision;
    if (kind == HC_RENDER_REQUEST_USER && mandatory) r->user_start_revision = r->request_revision;
    return true;
}

hc_command_result_t hc_power_request_on(hc_power_runtime_t *r, hc_control_state_t *c,
    const hc_render_snapshot_t *render, uint32_t generation, uint64_t epoch)
{
    if (!r || !c || !control_owner()) return HC_COMMAND_RESULT_FAILED;
    if (!epoch_live(generation, epoch)) return HC_COMMAND_RESULT_SAFETY_BLOCKED;
    if (!hc_power_recovery_ready(r, c, render)) return HC_COMMAND_RESULT_NOT_READY;
    if (r->activation_revision == UINT64_MAX ||
        !hc_tx_admission_start_check(generation, epoch)) return HC_COMMAND_RESULT_NOT_READY;
    const int64_t now = esp_timer_get_time();
    if (now < 0) return HC_COMMAND_RESULT_FAILED;
    /* Keep retained shared emergency history; reset only the owner's
     * completed working shutdown record before the new admitted start. */
    r->shutdown = (hc_shutdown_record_t){0};
    r->normal_off = false;
    r->transition_generation = generation;
    r->transition_epoch = epoch;
    r->transition_started_us = now;
    ++r->activation_revision;
    r->user_start_revision = 0;
    c->standby = false;
    c->measurement_context.power_state = HC_CONTEXT_STARTING;
    c->measurement_context.presentation_valid = false;
    c->measurement_context.settings_pending = true;
    c->power.start_blockers &= ~HC_POWER_BLOCK_EMERGENCY;
    phase(c, HC_POWER_PHASE_ON_GATE_GUARD, now);
    /* Check immediately before the GPIO command; no SDK call under spinlock.
     * A concurrent trip is handled immediately after the command too. */
    if (!hc_tx_admission_start_check(generation, epoch)) {
        if (!interrupted(r, c)) hc_power_fail(r, c, HC_POWER_FAULT_ADMISSION);
        return HC_COMMAND_RESULT_INTERRUPTED;
    }
    const int32_t err = gpio_set_level(HC_GPIO_MOSFET_GATE, 1U);
    c->power.gate = err == ESP_OK ? HC_POWER_OUTPUT_HIGH : HC_POWER_OUTPUT_UNKNOWN;
    c->power.phase_started_us = esp_timer_get_time();
    if (err != ESP_OK || elapsed(c->power.phase_started_us, now) < 0) {
        hc_power_fail(r, c, err != ESP_OK ? HC_POWER_FAULT_GATE : HC_POWER_FAULT_CLOCK);
        return HC_COMMAND_RESULT_FAILED;
    }
    if (interrupted(r, c)) return HC_COMMAND_RESULT_INTERRUPTED;
    if (!hc_tx_admission_start_check(generation, epoch)) {
        hc_power_fail(r, c, HC_POWER_FAULT_ADMISSION);
        return HC_COMMAND_RESULT_FAILED;
    }
    return HC_COMMAND_RESULT_ACCEPTED;
}

hc_command_result_t hc_power_request_off(hc_power_runtime_t *r, hc_control_state_t *c,
    uint32_t generation, uint64_t epoch)
{
    if (!r || !c || !control_owner()) return HC_COMMAND_RESULT_FAILED;
    if (!epoch_live(generation, epoch)) return HC_COMMAND_RESULT_SAFETY_BLOCKED;
    if (c->measurement_context.power_state != HC_CONTEXT_ACTIVE ||
        c->power.phase != HC_POWER_PHASE_IDLE) return HC_COMMAND_RESULT_INVALID_STATE;
    if (!hc_tx_admission_allowed()) {
        hc_power_fail(r, c, HC_POWER_FAULT_ADMISSION);
        return HC_COMMAND_RESULT_FAILED;
    }
    const int64_t now = esp_timer_get_time();
    if (now < 0) {
        hc_power_fail(r, c, HC_POWER_FAULT_CLOCK);
        return HC_COMMAND_RESULT_FAILED;
    }
    r->transition_generation = generation;
    r->transition_epoch = epoch;
    r->transition_started_us = now;
    c->measurement_context.power_state = HC_CONTEXT_STOPPING;
    c->measurement_context.presentation_valid = false;
    phase(c, HC_POWER_PHASE_OFF_DRAIN, now);
    if (!transition_publish(r, c, HC_RENDER_REQUEST_DRAIN, false, now))
        return c->power.faults ? HC_COMMAND_RESULT_FAILED : HC_COMMAND_RESULT_INTERRUPTED;
    return HC_COMMAND_RESULT_ACCEPTED;
}

bool hc_power_publish_user(hc_power_runtime_t *r, const hc_control_state_t *c,
    bool restart, uint32_t generation, uint64_t epoch)
{
    if (!r || !c || !control_owner() ||
        c->measurement_context.power_state != HC_CONTEXT_ACTIVE ||
        c->power.phase != HC_POWER_PHASE_IDLE || !r->activation_revision ||
        (restart && r->activation_revision == UINT64_MAX)) return false;
    const uint64_t activation = r->activation_revision + (restart ? 1U : 0U);
    if (!publish_request(r, c, HC_RENDER_REQUEST_USER, false, activation,
                         generation, epoch, esp_timer_get_time())) return false;
    r->activation_revision = activation;
    return true;
}

static bool confirm_user(hc_power_runtime_t *r, hc_control_state_t *c,
    const hc_render_completion_t *completion, int64_t now)
{
    const hc_frame_metadata_t *m = &completion->metadata;
    if (!completion->valid || completion->result != HC_FRAME_COMPLETED ||
        m->kind != HC_FRAME_USER || m->emergency_generation != r->transition_generation ||
        !r->user_start_revision || m->request_revision < r->user_start_revision ||
        m->request_revision > r->request_revision || !m->settings_revision ||
        completion->timestamp_us < 0 || completion->timestamp_us > now ||
        m->settings_revision > c->desired_settings_revision ||
        (c->measurement_context.presentation_valid &&
         m->settings_revision <= c->measurement_context.confirmed_settings_revision)) return false;
    c->measurement_context.confirmed_settings_revision = m->settings_revision;
    c->measurement_context.effect_id = m->animation_id;
    c->measurement_context.parameter = m->parameter;
    c->measurement_context.brightness = m->brightness;
    c->measurement_context.presentation_valid = true;
    c->measurement_context.settings_pending = m->settings_revision != c->desired_settings_revision;
    state_changed(c, now);
    return true;
}

static bool endpoint(hc_power_runtime_t *r, hc_control_state_t *c,
    const hc_render_snapshot_t *render, hc_frame_kind_t kind, int64_t now)
{
    if (!render_fresh(render, now) || !render->mandatory_completion.valid) return false;
    const hc_render_completion_t *done = &render->mandatory_completion;
    const hc_frame_metadata_t *m = &done->metadata;
    if (!done->frame_id || m->request_revision != r->endpoint_revision ||
        m->power_revision != r->endpoint_power_revision || !m->mandatory ||
        m->settings_revision != c->desired_settings_revision ||
        m->emergency_generation != r->transition_generation || m->kind != kind ||
        m->animation_id != c->desired_animation_id || m->parameter != c->desired_parameter ||
        m->brightness != c->desired_brightness || done->result != HC_FRAME_COMPLETED ||
        done->timestamp_us < c->power.phase_started_us || done->timestamp_us > now) {
        if (!interrupted(r, c)) hc_power_fail(r, c, HC_POWER_FAULT_ENDPOINT);
        return false;
    }
    if (!hc_snapshots_ack_render_completion(done->frame_id)) return false;
    if (interrupted(r, c)) return false;
    return true;
}

bool hc_power_normal_service(hc_power_runtime_t *r, hc_control_state_t *c,
    const hc_render_snapshot_t *render)
{
    if (!r || !c || !control_owner() || !r->context_enabled || c->power.faults) return false;
    const uint32_t previous = c->revision;
    const int64_t now = esp_timer_get_time();
    const hc_power_context_state_t power = c->measurement_context.power_state;
    if (power != HC_CONTEXT_STARTING && power != HC_CONTEXT_ACTIVE &&
        power != HC_CONTEXT_STOPPING) return false;
    if (interrupted(r, c)) return c->revision != previous;
    if (power == HC_CONTEXT_ACTIVE) {
        if (!hc_tx_admission_allowed()) hc_power_fail(r, c, HC_POWER_FAULT_ADMISSION);
        else if (render_fresh(render, now)) (void)confirm_user(r, c, &render->confirmed_user, now);
        return c->revision != previous;
    }
    const int64_t age = elapsed(now, r->transition_started_us);
    const int64_t guard = elapsed(now, c->power.phase_started_us);
    if (age < 0 || guard < 0 || age > HC_POWER_TRANSITION_MAX_US) {
        hc_power_fail(r, c, age < 0 || guard < 0 ? HC_POWER_FAULT_CLOCK : HC_POWER_FAULT_DEADLINE);
        return true;
    }
    if (c->power.phase != HC_POWER_PHASE_ON_GATE_GUARD &&
        c->power.phase != HC_POWER_PHASE_ON_OE_GUARD &&
        c->power.phase != HC_POWER_PHASE_OFF_GATE_GUARD && !hc_tx_admission_allowed()) {
        hc_power_fail(r, c, HC_POWER_FAULT_ADMISSION);
        return true;
    }
    switch (c->power.phase) {
    case HC_POWER_PHASE_ON_GATE_GUARD:
        if (guard > HC_POWER_GATE_ON_MAX_US) hc_power_fail(r, c, HC_POWER_FAULT_DEADLINE);
        else if (guard >= HC_POWER_GATE_ON_MIN_US) {
            if (!hc_tx_admission_start_check(r->transition_generation, r->transition_epoch)) {
                if (!interrupted(r, c)) hc_power_fail(r, c, HC_POWER_FAULT_ADMISSION);
                break;
            }
            const int32_t err = gpio_set_level(HC_GPIO_LEVEL_SHIFTER_OE, 0U);
            c->power.oe = err == ESP_OK ? HC_POWER_OUTPUT_LOW : HC_POWER_OUTPUT_UNKNOWN;
            const int64_t after = esp_timer_get_time();
            if (err != ESP_OK || elapsed(after, now) < 0)
                hc_power_fail(r, c, err != ESP_OK ? HC_POWER_FAULT_OE : HC_POWER_FAULT_CLOCK);
            else {
                phase(c, HC_POWER_PHASE_ON_OE_GUARD, after);
                if (!interrupted(r, c) && !hc_tx_admission_start_check(r->transition_generation, r->transition_epoch))
                    hc_power_fail(r, c, HC_POWER_FAULT_ADMISSION);
            }
        }
        break;
    case HC_POWER_PHASE_ON_OE_GUARD:
        if (guard > HC_POWER_OE_ON_MAX_US) hc_power_fail(r, c, HC_POWER_FAULT_DEADLINE);
        else if (guard >= HC_POWER_OE_ON_MIN_US) {
            if (!hc_tx_admission_grant(r->transition_generation, r->transition_epoch)) {
                if (!interrupted(r, c)) hc_power_fail(r, c, HC_POWER_FAULT_ADMISSION);
                break;
            }
            phase(c, HC_POWER_PHASE_ON_VISUAL, now);
            (void)transition_publish(r, c, HC_RENDER_REQUEST_ON, false, now);
        }
        break;
    case HC_POWER_PHASE_ON_VISUAL:
        if (guard >= HC_POWER_ON_VISUAL_US) {
            phase(c, HC_POWER_PHASE_ON_USER_ENDPOINT, now);
            (void)transition_publish(r, c, HC_RENDER_REQUEST_USER, true, now);
        }
        break;
    case HC_POWER_PHASE_ON_USER_ENDPOINT:
        if (guard > HC_POWER_ENDPOINT_MAX_US) hc_power_fail(r, c, HC_POWER_FAULT_DEADLINE);
        else if (endpoint(r, c, render, HC_FRAME_USER, now)) {
            const hc_animation_descriptor_t *d;
            if (hc_animation_registry_find(c->desired_animation_id, &d) != ESP_OK) {
                hc_power_fail(r, c, HC_POWER_FAULT_ENDPOINT);
                break;
            }
            c->measurement_context.power_state = HC_CONTEXT_ACTIVE;
            c->measurement_context.presentation_valid = false;
            phase(c, HC_POWER_PHASE_IDLE, now);
            if (!confirm_user(r, c, &render->mandatory_completion, now)) {
                hc_power_fail(r, c, HC_POWER_FAULT_ENDPOINT);
                break;
            }
            if (d->frame_interval_us &&
                !transition_publish(r, c, HC_RENDER_REQUEST_USER, false, now)) break;
            if (c->measurement_context.power_completion_revision != UINT64_MAX)
                ++c->measurement_context.power_completion_revision;
        }
        break;
    case HC_POWER_PHASE_OFF_DRAIN:
        if (guard > HC_POWER_DRAIN_MAX_US) hc_power_fail(r, c, HC_POWER_FAULT_DEADLINE);
        else if (render_fresh(render, now) && render->drained_request_revision == r->endpoint_revision &&
                 render->free_count == render->buffer_count && !render->outstanding_count &&
                 !render->ready_count) {
            phase(c, HC_POWER_PHASE_OFF_VISUAL, now);
            (void)transition_publish(r, c, HC_RENDER_REQUEST_OFF, false, now);
        }
        break;
    case HC_POWER_PHASE_OFF_VISUAL:
        if (guard >= HC_POWER_OFF_VISUAL_US) {
            phase(c, HC_POWER_PHASE_OFF_BLACK_ENDPOINT, now);
            (void)transition_publish(r, c, HC_RENDER_REQUEST_BLACK, true, now);
        }
        break;
    case HC_POWER_PHASE_OFF_BLACK_ENDPOINT:
        if (guard > HC_POWER_ENDPOINT_MAX_US) hc_power_fail(r, c, HC_POWER_FAULT_DEADLINE);
        else if (endpoint(r, c, render, HC_FRAME_BLACK, now))
            begin_off(r, c, NULL, now, true);
        break;
    case HC_POWER_PHASE_OFF_GATE_GUARD: /* serviced independently above */
        break;
    default:
        hc_power_fail(r, c, HC_POWER_FAULT_ENDPOINT);
        break;
    }
    return c->revision != previous;
}
#endif
