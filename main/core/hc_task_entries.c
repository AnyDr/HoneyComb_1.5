#include "hc_task_entries.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hc_bootstrap.h"
#include "hc_commands.h"
#include "hc_event_diagnostics.h"
#include "hc_control_policy.h"
#include "hc_recovery_policy.h"
#include "hc_power.h"
#if !HC_DIAG_ACTIVE_PROFILE
#include "hc_settings.h"
#endif
#include "hc_emergency.h"
#include "hc_safety.h"
#include "safety_config.h"
#include "hc_snapshots.h"
#include "hc_tasks.h"
#include "hc_input.h"
#include "hc_system_monitor.h"
#include "hc_led_render.h"
#include "hc_render_schedule.h"
#include "system_monitor_config.h"
#include "task_config.h"
#include "hc_current_sensor.h"
#include "hc_temperature_sensor.h"
#include "hc_telemetry_policy.h"
#include "hc_energy_meter.h"
#include "esp_timer.h"

static const char *const TAG = "HC_FOUNDATION";

static void park_aborted(hc_task_id_t id)
{
    hc_tasks_mark_aborted(id);
    /* All locks have been released. Only suspend self; even an accidental
     * resume cannot enter normal operation. Resources retained until reboot. */
    for (;;) {
        vTaskSuspend(NULL);
    }
}

static bool acknowledge_release(hc_task_id_t id)
{
    return hc_tasks_mark_entry_started(id) &&
           hc_bootstrap_acknowledge_task(id) &&
           hc_bootstrap_wait_prepare(id) &&
           hc_bootstrap_mark_prepared(id) &&
           hc_bootstrap_wait_task_release(id) &&
           hc_bootstrap_mark_operation(id);
}

static void wait_notification_for(TickType_t ticks)
{
    uint32_t notification = 0;
    /* Do not clear bits on entry. An event arriving before this wait is
     * pending. Clear observed bits on exit; authoritative state is rechecked. */
    (void)xTaskNotifyWaitIndexed(HC_NOTIFY_INDEX, 0U, UINT32_MAX,
                                 &notification, ticks);
}

void hc_task_safety_entry(void *parameters)
{
    (void)parameters;
    if (!acknowledge_release(HC_TASK_SAFETY)) {
        park_aborted(HC_TASK_SAFETY);
    }
    (void)hc_tasks_progress_start(HC_TASK_SAFETY);
    for (;;) {
        hc_safety_service();
        (void)hc_tasks_progress_complete(HC_TASK_SAFETY);
        /* Notifications wake early; absence of notifications cannot stop the
         * protection checks. No independent timer or additional task. */
        const TickType_t ticks = pdMS_TO_TICKS(HC_SAFETY_SERVICE_INTERVAL_MS);
        wait_notification_for(ticks ? ticks : 1U);
    }
}

#if HC_DIAG_TEST_BLACK_FRAME_TX
/* Called only by Control after RELEASE. Poll at most for the finite grant
 * window; notifications are hints, the held completion is authoritative. */
static bool black_test_poll(int64_t deadline)
{
    const int64_t now = esp_timer_get_time();
    if (now < 0 || now >= deadline) {
        (void)hc_tx_admission_revoke();
        ESP_LOGE(TAG, "BLACK TX ABORT: completion/ack window expired; TX locked");
        return false;
    }
    if (!hc_tx_admission_allowed()) (void)hc_tx_admission_revoke();
    hc_render_snapshot_t snapshot;
    if (!hc_snapshots_get_render_metrics(&snapshot) || !snapshot.valid ||
        !snapshot.mandatory_completion.valid) return true;
    const hc_render_completion_t *completion = &snapshot.mandatory_completion;
    /* Revoke before acknowledging, even on failure or malformed metadata. */
    if (!hc_tx_admission_revoke()) {
        ESP_LOGE(TAG, "BLACK TX ABORT: revoke failed");
        return false;
    }
    if (!completion->frame_id || !completion->metadata.mandatory ||
        completion->metadata.kind != HC_FRAME_BLACK ||
        completion->metadata.request_revision != 1U ||
        completion->metadata.settings_revision != 0U || completion->metadata.power_revision != 0U) {
        ESP_LOGE(TAG, "BLACK TX ABORT: unexpected completion; TX locked");
        return false;
    }
    /* If the snapshot lock is busy, retry on the next bounded Control pass.
     * Admission is already revoked; Render may retain the endpoint. */
    if (!hc_snapshots_ack_render_completion(completion->frame_id)) return true;
    hc_emergency_state_t emergency;
    hc_render_fault_t fault;
    const bool success = completion->result == HC_FRAME_COMPLETED &&
        completion->timestamp_us >= deadline - HC_DIAG_BLACK_FRAME_WINDOW_US &&
        completion->timestamp_us < deadline && esp_timer_get_time() < deadline &&
        hc_emergency_get(&emergency) && !emergency.latched &&
        emergency.generation == completion->metadata.emergency_generation &&
        hc_render_fault_get(&fault) && !fault.count &&
        !hc_tx_admission_allowed() && snapshot.prepared == 1U &&
        snapshot.submitted == 1U && snapshot.completed == 1U && snapshot.returned == 1U &&
        snapshot.max_outstanding == 1U && snapshot.buffer_count != 0U &&
        snapshot.free_count == snapshot.buffer_count && !snapshot.ready_count &&
        !snapshot.outstanding_count && !snapshot.quarantine_count &&
        !snapshot.encode_errors && !snapshot.tx_errors && !snapshot.timeouts && !snapshot.fault_count;
    if (success) ESP_LOGI(TAG, "BLACK TX COMPLETE: one matching DMA result; TX locked; LED activation prohibited");
    else ESP_LOGE(TAG, "BLACK TX ABORT: endpoint not qualified; TX locked");
    return false;
}
#endif

#if HC_DIAG_TEST_STATIC_DIRTY
static bool static_test_poll(int64_t deadline)
{
    const int64_t now = esp_timer_get_time();
    int64_t grant_deadline;
    bool done;
    if (now < 0 || now >= deadline ||
        !hc_tx_admission_static_status(&grant_deadline, &done) || grant_deadline != deadline)
        goto failed;
    if (!done) {
        if (!hc_tx_admission_allowed()) goto failed;
        return true;
    }
    /* Only the Control owner revokes. A busy diagnostic snapshot cannot keep
     * the grant open; retry the read only within the original deadline. */
    if (!hc_tx_admission_revoke()) goto failed;
    hc_render_snapshot_t s;
    if (!hc_snapshots_get_render_metrics(&s) || !s.valid) return true;
    hc_emergency_state_t emergency;
    hc_render_fault_t fault;
    if (s.prepared != HC_DIAG_STATIC_FRAMES || s.submitted != HC_DIAG_STATIC_FRAMES ||
        s.completed != HC_DIAG_STATIC_FRAMES || s.returned != HC_DIAG_STATIC_FRAMES ||
        s.missed || s.dropped || s.fault_count || s.encode_errors || s.tx_errors || s.timeouts ||
        !s.buffer_count || s.free_count != s.buffer_count || s.ready_count || s.outstanding_count ||
        s.quarantine_count || s.mandatory_completion.valid || s.scheduling_active ||
        !s.latest_completion.valid || s.latest_completion.result != HC_FRAME_COMPLETED ||
        s.latest_completion.metadata.request_revision != HC_DIAG_STATIC_FRAMES ||
        s.latest_completion.metadata.kind != HC_FRAME_BLACK ||
        !hc_emergency_get(&emergency) || emergency.latched ||
        emergency.generation != s.latest_completion.metadata.emergency_generation ||
        !hc_render_fault_get(&fault) || fault.count || hc_tx_admission_allowed() || esp_timer_get_time() >= deadline)
        goto failed;
    ESP_LOGI(TAG, "STATIC DIRTY COMPLETE: 3 frames, 3 duplicate revisions rejected; TX locked");
    return false;
failed:
    (void)hc_tx_admission_revoke();
    ESP_LOGE(TAG, "STATIC DIRTY ABORT: test not qualified; TX locked");
    return false;
}
#endif

#if HC_DIAG_TEST_DYNAMIC_30FPS
static bool dynamic_test_poll(int64_t deadline)
{
    const int64_t now = esp_timer_get_time();
    if (now >= 0 && now < deadline && hc_tx_admission_allowed()) return true;
    const bool revoked = hc_tx_admission_revoke();
    /* This is an admission stop, not a PASS or physical TX completion.
     * Render retains any outstanding descriptor and continues diagnostics. */
    if (revoked && now >= deadline)
        ESP_LOGI(TAG, "DYNAMIC 30FPS STOP: TX admission locked; Render services any outstanding DMA");
    else
        ESP_LOGE(TAG, "DYNAMIC 30FPS ABORT: grant inhibited or revoke failed");
    return false;
}
#endif

#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED && !HC_DIAG_ACTIVE_PROFILE
/* Observe owner state after service, never before protective output commands.
 * No per-frame logs: emit only a new confirmed settings revision or first
 * user endpoint after activation. All observations are software metadata. */
static void trace_control(const hc_control_state_t *c)
{
    static bool seen, presented;
    static hc_power_context_state_t previous_state;
    static hc_power_snapshot_t previous;
    static bool previous_tx;
    static uint64_t confirmed;
    const hc_measurement_context_t *m = &c->measurement_context;
    const bool tx = hc_tx_admission_allowed();
    if (!seen || previous_state != m->power_state || previous.phase != c->power.phase ||
        previous.gate != c->power.gate || previous.oe != c->power.oe ||
        previous.faults != c->power.faults || previous_tx != tx) {
        (void)hc_event_diag_push(&(hc_event_diag_t){.timestamp_us = esp_timer_get_time(), .kind = HC_EVENT_POWER,
            .data.power = {.before = seen ? previous_state : HC_CONTEXT_UNKNOWN,
                .after = m->power_state, .phase = c->power.phase,
                .gate = c->power.gate, .oe = c->power.oe, .faults = c->power.faults, .tx_allowed = tx}});
        previous_state = m->power_state;
        previous = c->power;
        previous_tx = tx;
        seen = true;
    }
    if (m->presentation_valid && (!presented || confirmed != m->confirmed_settings_revision)) {
        (void)hc_event_diag_push(&(hc_event_diag_t){.timestamp_us = esp_timer_get_time(), .kind = HC_EVENT_PRESENTATION,
            .data.presentation = {.revision = m->confirmed_settings_revision, .effect = m->effect_id,
                .parameter = m->parameter, .brightness = m->brightness}});
        confirmed = m->confirmed_settings_revision;
    }
    presented = m->presentation_valid;
}
#endif

void hc_task_control_entry(void *parameters)
{
    (void)parameters;
    if (!acknowledge_release(HC_TASK_CONTROL)) {
        park_aborted(HC_TASK_CONTROL);
    }
    (void)hc_tasks_progress_start(HC_TASK_CONTROL);
    /* Bootstrap accepted inactive outputs. Revoke before any normal service. */
    const bool revoked = hc_tx_admission_revoke();
    hc_control_state_t control = hc_control_initial_state(esp_timer_get_time(), revoked);
#if HC_DIAG_TEST_HEADLESS_RENDER || HC_DIAG_TEST_BLACK_FRAME_TX || HC_DIAG_TEST_STATIC_DIRTY || HC_DIAG_TEST_DYNAMIC_30FPS
    /* Isolated diagnostics do not establish normal lamp power context. */
    control.measurement_context.valid = false;
#endif
    hc_power_runtime_t power = {0};
    hc_power_init(&power, &control, revoked);
    bool state_dirty = true;
    (void)hc_power_service(&power, &control);
    bool recovery_pending = false;
    hc_command_t recovery_command = {0};
#if !HC_DIAG_ACTIVE_PROFILE
    hc_settings_t settings;
    if (!hc_settings_init(&settings)) {
        control.settings_valid = false;
        hc_power_fail(&power, &control, HC_POWER_FAULT_PUBLICATION);
    }
    bool transition_pending = false, transition_on = false;
    hc_command_t transition_command = {0};
    /* One bounded owner-local scratch copy; avoid adding it to Control stack. */
    static hc_render_snapshot_t render;
#endif
#if HC_DIAG_TEST_BLACK_FRAME_TX || HC_DIAG_TEST_STATIC_DIRTY || HC_DIAG_TEST_DYNAMIC_30FPS
    bool diagnostic_decided = false;
#endif
#if HC_DIAG_TEST_BLACK_FRAME_TX
    int64_t black_deadline = 0;
    bool black_pending = false;
#elif HC_DIAG_TEST_STATIC_DIRTY
    int64_t static_deadline = 0;
    bool static_pending = false;
#elif HC_DIAG_TEST_DYNAMIC_30FPS
    int64_t dynamic_deadline = 0;
    bool dynamic_pending = false;
#endif
    for (;;) {
        /* Protective outputs precede optional copies, logs and ordinary commands. */
        if (hc_power_service(&power, &control)) state_dirty = true;
#if !HC_DIAG_ACTIVE_PROFILE
        const hc_render_snapshot_t *view = hc_snapshots_get_render_metrics(&render) ? &render : NULL;
        if (hc_power_update_readiness(&power, &control, view)) state_dirty = true;
        if (hc_power_normal_service(&power, &control, view)) state_dirty = true;
        if (hc_power_service(&power, &control)) state_dirty = true;
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
        trace_control(&control);
#endif
        if (transition_pending) {
            hc_emergency_state_t e;
            hc_command_result_t outcome = HC_COMMAND_RESULT_ACCEPTED;
            if (control.power.faults || control.measurement_context.power_state == HC_CONTEXT_FAULT)
                outcome = HC_COMMAND_RESULT_FAILED;
            else if (!hc_emergency_get(&e) || e.latched ||
                     e.generation != power.transition_generation ||
                     e.admission_epoch != power.transition_epoch)
                outcome = HC_COMMAND_RESULT_INTERRUPTED;
            else if ((transition_on && control.measurement_context.power_state == HC_CONTEXT_ACTIVE) ||
                     (!transition_on && control.standby && control.power.phase == HC_POWER_PHASE_IDLE))
                outcome = HC_COMMAND_RESULT_EXECUTED;
            if (outcome != HC_COMMAND_RESULT_ACCEPTED) {
                (void)hc_commands_record_completion(&transition_command, outcome);
                transition_pending = false;
            }
        }
#endif
        if (state_dirty) {
            if (hc_snapshots_publish_control(&control)) {
                state_dirty = false;
                (void)hc_tasks_mark_control_status(control.control_status);
            } else if (control.publication_errors != UINT32_MAX) {
                ++control.publication_errors;
            }
        }
        if (control.power.phase == HC_POWER_PHASE_OFF_GATE_GUARD) {
            /* One tick is not the guard itself: service checks monotonic time. */
            (void)hc_tasks_progress_complete(HC_TASK_CONTROL);
            wait_notification_for(1U);
            continue;
        }
        if (recovery_pending) {
            hc_recovery_record_t record;
#if !HC_DIAG_ACTIVE_PROFILE
            if (hc_recovery_get(&record)) {
                const int64_t now = esp_timer_get_time();
                const bool expired = now < recovery_command.timestamp_us ||
                    now - recovery_command.timestamp_us >= HC_COMMAND_TTL_US;
                hc_command_result_t outcome = HC_COMMAND_RESULT_ACCEPTED;
                if (record.status == HC_RECOVERY_COMMITTED) {
                    uint64_t epoch = 0;
                    if (!expired && hc_power_recovery_ready(&power, &control, view) &&
                        hc_recovery_take_commit(&recovery_command, &epoch)) {
                        outcome = hc_power_request_on(&power, &control, view,
                            recovery_command.emergency_generation, epoch);
                        if (outcome == HC_COMMAND_RESULT_ACCEPTED) {
                            transition_pending = transition_on = true;
                            transition_command = recovery_command;
                            recovery_pending = false;
                            /* Cue acknowledges the admitted start, not its final endpoint.
                             * Use the new epoch after the Safety recovery commit. */
                            (void)hc_tasks_publish_feedback(HC_FEEDBACK_ACTIVE, power.transition_epoch);
                        }
                    } else outcome = expired ? HC_COMMAND_RESULT_EXPIRED : HC_COMMAND_RESULT_SAFETY_BLOCKED;
                    if (outcome != HC_COMMAND_RESULT_ACCEPTED) {
                        /* A cleared latch cannot leave an abandoned start authorized. */
                        hc_emergency_state_t e;
                        if (!hc_emergency_get(&e) || !e.latched)
                            hc_power_fail(&power, &control, HC_POWER_FAULT_ADMISSION);
                    }
                    state_dirty = true;
                } else if (expired || record.status == HC_RECOVERY_CANCELLED ||
                           record.status == HC_RECOVERY_DENIED ||
                           record.status == HC_RECOVERY_NONE ||
                           record.status == HC_RECOVERY_CONSUMED ||
                           (record.status == HC_RECOVERY_PROVISIONAL &&
                            (!hc_power_recovery_ready(&power, &control, view) ||
                             !hc_recovery_request_commit(&recovery_command)))) {
                    outcome = expired ? HC_COMMAND_RESULT_EXPIRED : HC_COMMAND_RESULT_SAFETY_BLOCKED;
                    if (!hc_recovery_cancel(&recovery_command)) {
                        hc_emergency_state_t e;
                        if (!hc_emergency_get(&e) || !e.latched) {
                            hc_power_fail(&power, &control, HC_POWER_FAULT_ADMISSION);
                            state_dirty = true;
                        }
                    }
                }
                if (outcome != HC_COMMAND_RESULT_ACCEPTED) {
                    (void)hc_commands_record_completion(&recovery_command, outcome);
                    recovery_pending = false;
                }
            }
#else
            const int64_t recovery_now = esp_timer_get_time();
            if (recovery_now < recovery_command.timestamp_us ||
                recovery_now - recovery_command.timestamp_us >= HC_COMMAND_TTL_US) {
                (void)hc_recovery_cancel(&recovery_command);
                (void)hc_commands_record_completion(&recovery_command, HC_COMMAND_RESULT_EXPIRED);
                recovery_pending = false;
            } else if (hc_recovery_get(&record) && record.status != HC_RECOVERY_PENDING) {
                /* No actual ON backend/commit path yet. Even a provisional
                 * authorization cannot clear the latch or energize outputs. */
                const hc_command_result_t result = record.status == HC_RECOVERY_CANCELLED ?
                    HC_COMMAND_RESULT_SAFETY_BLOCKED :
                    (record.blockers & ~HC_RECOVERY_BLOCK_BACKEND) ?
                    HC_COMMAND_RESULT_SAFETY_BLOCKED : HC_COMMAND_RESULT_NOT_READY;
                (void)hc_recovery_cancel(&recovery_command);
                (void)hc_commands_record_completion(&recovery_command, result);
                recovery_pending = false;
            }
#endif
        }
#if HC_DIAG_TEST_BLACK_FRAME_TX || HC_DIAG_TEST_STATIC_DIRTY || HC_DIAG_TEST_DYNAMIC_30FPS
        /* No diagnostic grant before all mandatory owners register and
         * complete their first service. Retain the original one-shot grant. */
        const bool diagnostic_blocked = control.power.faults ||
            (control.power.start_blockers & HC_POWER_BLOCK_EMERGENCY);
        const bool diagnostic_ready = !diagnostic_blocked && hc_tasks_mandatory_progress_ready();
        if (!diagnostic_decided && (diagnostic_ready || diagnostic_blocked)) {
            diagnostic_decided = true;
#if HC_DIAG_TEST_BLACK_FRAME_TX
            black_pending = diagnostic_ready && hc_tx_admission_grant_black_test(&black_deadline);
            if (black_pending) ESP_LOGI(TAG, "BLACK TX START: isolated diagnostic, one reservation, 250 ms window");
            else ESP_LOGE(TAG, "BLACK TX ABORT: grant denied; TX locked");
#elif HC_DIAG_TEST_STATIC_DIRTY
            static_pending = diagnostic_ready && hc_tx_admission_grant_static_test(&static_deadline);
            if (static_pending) ESP_LOGI(TAG, "STATIC DIRTY START: isolated 3 s test, 3 reservations, 4 s window");
            else ESP_LOGE(TAG, "STATIC DIRTY ABORT: grant denied; TX locked");
#elif HC_DIAG_TEST_DYNAMIC_30FPS
            dynamic_pending = diagnostic_ready && hc_tx_admission_grant_dynamic_test(&dynamic_deadline);
            if (dynamic_pending) ESP_LOGI(TAG, "DYNAMIC 30FPS START: isolated 60 s diagnostic; LED activation prohibited");
            else ESP_LOGE(TAG, "DYNAMIC 30FPS ABORT: grant denied; TX locked");
#endif
        }
#endif
#if HC_DIAG_TEST_BLACK_FRAME_TX
        if (black_pending) black_pending = black_test_poll(black_deadline);
#elif HC_DIAG_TEST_STATIC_DIRTY
        if (static_pending) static_pending = static_test_poll(static_deadline);
#elif HC_DIAG_TEST_DYNAMIC_30FPS
        if (dynamic_pending) dynamic_pending = dynamic_test_poll(dynamic_deadline);
#endif
        hc_command_t command;
        const int64_t batch_start = esp_timer_get_time();
        unsigned processed = 0;
        while (processed < HC_CONTROL_BATCH_COMMANDS && hc_commands_receive(&command)) {
            if (hc_power_service(&power, &control)) state_dirty = true;
            hc_emergency_state_t emergency;
            const int64_t now = esp_timer_get_time();
            const bool valid = hc_emergency_get(&emergency);
            hc_command_result_t result = valid ?
                hc_control_disposition(&command, now, control.measurement_context.power_state,
#if !HC_DIAG_ACTIVE_PROFILE
                    control.settings_valid && control.control_status != HC_SUBSYSTEM_FAILED &&
                    hc_tasks_mandatory_progress_ready(),
#else
                    !state_dirty && control.control_status != HC_SUBSYSTEM_FAILED,
#endif
                    emergency.latched, emergency.generation, emergency.admission_epoch) :
                HC_COMMAND_RESULT_SAFETY_BLOCKED;
            bool deferred = false;
            if (command.operation == HC_COMMAND_OP_POWER_OFF && recovery_pending &&
                valid && command.emergency_generation == emergency.generation &&
                command.admission_epoch == emergency.admission_epoch &&
                now >= command.timestamp_us && now - command.timestamp_us < HC_COMMAND_TTL_US) {
                if (!hc_recovery_cancel(&recovery_command)) {
#if !HC_DIAG_ACTIVE_PROFILE
                    hc_emergency_state_t e;
                    if (!hc_emergency_get(&e) || !e.latched) {
                        hc_power_fail(&power, &control, HC_POWER_FAULT_ADMISSION);
                        state_dirty = true;
                    }
#endif
                }
                (void)hc_commands_record_completion(&recovery_command, HC_COMMAND_RESULT_INTERRUPTED);
                recovery_pending = false;
            }
            if (valid && emergency.latched && hc_command_manual_recovery(&command) &&
                command.emergency_generation == emergency.generation &&
                command.admission_epoch == emergency.admission_epoch &&
                command.timestamp_us > emergency.timestamp_us && now >= command.timestamp_us) {
                if (now - command.timestamp_us >= HC_COMMAND_TTL_US)
                    result = HC_COMMAND_RESULT_EXPIRED;
                else if (recovery_pending) result = HC_COMMAND_RESULT_BUSY;
                else if (!state_dirty && control.standby && !control.power.faults &&
                    control.power.phase == HC_POWER_PHASE_IDLE &&
#if !HC_DIAG_ACTIVE_PROFILE
                    hc_power_recovery_ready(&power, &control, view) &&
#endif
                    hc_recovery_request(&command)) {
                    recovery_command = command;
                    recovery_pending = deferred = true;
                }
            }
#if !HC_DIAG_ACTIVE_PROFILE
            if (!deferred && result == HC_COMMAND_RESULT_ACCEPTED) {
                const uint32_t revision = control.revision;
                const bool on = command.operation == HC_COMMAND_OP_POWER_ON ||
                    (command.operation == HC_COMMAND_OP_POWER_TOGGLE && control.standby);
                const bool off = command.operation == HC_COMMAND_OP_POWER_OFF ||
                    (command.operation == HC_COMMAND_OP_POWER_TOGGLE && !control.standby);
                if (on || off) {
                    result = (transition_pending || recovery_pending) ? HC_COMMAND_RESULT_BUSY :
                        on ? hc_power_request_on(&power, &control, view, emergency.generation, emergency.admission_epoch) :
                             hc_power_request_off(&power, &control, emergency.generation, emergency.admission_epoch);
                    if (result == HC_COMMAND_RESULT_ACCEPTED) {
                        transition_pending = deferred = true;
                        transition_on = on;
                        transition_command = command;
                        /* Match V1.0: acknowledge the successful transition start.
                         * Terminal completion is still deferred; Input owns playback. */
                        (void)hc_tasks_publish_feedback(on ? HC_FEEDBACK_ACTIVE : HC_FEEDBACK_STANDBY,
                                                        power.transition_epoch);
                    }
                } else {
                    hc_settings_t candidate;
                    bool limit = false;
                    result = hc_settings_propose(&settings, &command, &candidate, &limit);
                    if (result == HC_COMMAND_RESULT_ACCEPTED) {
                        const hc_animation_descriptor_t *descriptor;
                        int32_t value;
                        if (!hc_settings_current(&candidate, &descriptor, &value) ||
                            control.desired_settings_revision == UINT64_MAX) {
                            result = HC_COMMAND_RESULT_FAILED;
                        } else {
                            hc_control_state_t next = control;
                            next.desired_brightness = candidate.brightness;
                            next.desired_animation_id = descriptor->id;
                            next.desired_parameter = value;
                            ++next.desired_settings_revision;
                            next.desired_settings_timestamp_us = now;
                            next.measurement_context.settings_revision = next.desired_settings_revision;
                            next.measurement_context.settings_pending = true;
                            if (next.revision != UINT32_MAX) ++next.revision;
                            next.timestamp_us = now;
                            if (hc_power_publish_user(&power, &next, candidate.selected != settings.selected,
                                                      emergency.generation, emergency.admission_epoch)) {
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
                                hc_event_diag_t event = {.kind = HC_EVENT_SETTINGS,
                                    .data.settings = {.revision = next.desired_settings_revision,
                                        .id = command.identifier, .source = command.source,
                                        .before_brightness = control.desired_brightness, .after_brightness = next.desired_brightness,
                                        .before_effect = control.desired_animation_id, .after_effect = next.desired_animation_id,
                                        .before_parameter = control.desired_parameter, .after_parameter = next.desired_parameter}};
#endif
                                settings = candidate;
                                control = next;
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
                                event.timestamp_us = esp_timer_get_time();
                                (void)hc_event_diag_push(&event);
#endif
                                result = HC_COMMAND_RESULT_EXECUTED;
                            } else {
                                hc_emergency_state_t e;
                                result = hc_emergency_get(&e) && !e.latched &&
                                    e.admission_epoch == emergency.admission_epoch ?
                                    HC_COMMAND_RESULT_FAILED : HC_COMMAND_RESULT_INTERRUPTED;
                            }
                        }
                    }
                    if ((command.source == HC_COMMAND_SOURCE_EC11 || command.source == HC_COMMAND_SOURCE_VC02) &&
                        (result == HC_COMMAND_RESULT_EXECUTED || (result == HC_COMMAND_RESULT_NO_CHANGE && limit)))
                        (void)hc_tasks_publish_feedback(limit ? HC_FEEDBACK_LIMIT : HC_FEEDBACK_ROTATION,
                                                        emergency.admission_epoch);
                }
                if (control.revision != revision) state_dirty = true;
            }
#else
            /* Diagnostic profiles never dispatch a production operation. */
            if (!deferred && result == HC_COMMAND_RESULT_ACCEPTED)
                result = HC_COMMAND_RESULT_NOT_READY;
#endif
            if (!deferred) (void)hc_commands_record_completion(&command, result);
            ++processed;
            if (control.power.phase == HC_POWER_PHASE_OFF_GATE_GUARD ||
                now < batch_start || esp_timer_get_time() - batch_start >= HC_CONTROL_BATCH_BUDGET_US)
                break;
        }
        /* A notification may already be pending under continuous FIFO load.
         * Actually block one tick after work; taskYIELD/notify alone is not
         * enough to let lower-priority Core 0 owners run. */
        if (hc_power_service(&power, &control)) {
            state_dirty = true;
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED && !HC_DIAG_ACTIVE_PROFILE
            trace_control(&control);
#endif
            (void)hc_tasks_progress_complete(HC_TASK_CONTROL);
            /* Publish updated state on the next pass, before a long idle wait. */
            continue;
        }
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED && !HC_DIAG_ACTIVE_PROFILE
        trace_control(&control);
#endif
        (void)hc_tasks_progress_complete(HC_TASK_CONTROL);
        if (control.power.phase == HC_POWER_PHASE_OFF_GATE_GUARD) {
            wait_notification_for(1U);
            continue;
        }
        if (processed) {
            vTaskDelay(1U);
            continue;
        }
#if !HC_DIAG_ACTIVE_PROFILE
        if (transition_pending || recovery_pending) {
            wait_notification_for(1U);
            continue;
        }
#endif
        /* A concurrent producer stores authoritative data before notifying.
         * Periodic service also retries an unsuccessful snapshot publication. */
        const TickType_t service_ticks = pdMS_TO_TICKS(HC_CONTROL_SERVICE_INTERVAL_MS);
#if HC_DIAG_TEST_BLACK_FRAME_TX
        /* Retry transient snapshot contention only during the finite test. */
        if (black_pending) wait_notification_for(1U);
        else
#elif HC_DIAG_TEST_STATIC_DIRTY
        if (static_pending) wait_notification_for(pdMS_TO_TICKS(50U));
        else
#elif HC_DIAG_TEST_DYNAMIC_30FPS
        if (dynamic_pending) wait_notification_for(pdMS_TO_TICKS(50U));
        else
#endif
        wait_notification_for(service_ticks ? service_ticks : 1U);
    }
}

/* Existing owner snapshots are sampled without waiting; unknown input does
 * not fabricate context or downgrade a previously requested accelerated mode. */
static bool telemetry_observe_inputs(hc_telemetry_snapshot_t *s)
{
    hc_control_state_t control;
    hc_safety_snapshot_t safety;
    const bool copied = hc_snapshots_get_telemetry_inputs(&control, &safety);
    const int64_t now = esp_timer_get_time();
    const bool request_valid = copied && safety.acquisition_request_valid &&
        safety.timestamp_us >= 0 && safety.timestamp_us <= now;
    bool changed = s->safety_request_valid != request_valid;
    s->safety_request_valid = request_valid;
    if (request_valid) {
        changed |= s->current.acceleration_requested != safety.current_accelerated ||
                   s->temperature.acceleration_requested != safety.temperature_accelerated;
        s->current.acceleration_requested = safety.current_accelerated;
        s->temperature.acceleration_requested = safety.temperature_accelerated;
    }
    const bool control_valid = copied && control.valid &&
        control.timestamp_us >= 0 && control.timestamp_us <= now;
    hc_energy_meter_observe(control_valid ? &control.measurement_context : NULL);
    if (hc_current_sensor_observe(&s->current,
            control_valid ? &control.measurement_context : NULL,
            control_valid ? control.telemetry_refresh_revision : 0U))
        changed = true;
    if (!copied && s->input_read_errors != UINT32_MAX) {
        ++s->input_read_errors;
        changed = true;
    }
    return changed;
}

void hc_task_telemetry_entry(void *parameters)
{
    (void)parameters;
    if (!hc_tasks_mark_entry_started(HC_TASK_TELEMETRY) ||
        !hc_bootstrap_acknowledge_task(HC_TASK_TELEMETRY) ||
        !hc_bootstrap_wait_prepare(HC_TASK_TELEMETRY)) {
        park_aborted(HC_TASK_TELEMETRY);
    }
    hc_telemetry_snapshot_t snapshot = {.telemetry_status = HC_SUBSYSTEM_DEGRADED};
    /* Sensor init failure is a degraded channel, not a mandatory task failure.
     * PREPARE does not acquire measurements or authorize power. */
    hc_current_sensor_init(&snapshot.current);
    hc_temperature_sensor_init(&snapshot.temperature);
    if (!hc_bootstrap_mark_prepared(HC_TASK_TELEMETRY) ||
        !hc_bootstrap_wait_task_release(HC_TASK_TELEMETRY) ||
        !hc_bootstrap_mark_operation(HC_TASK_TELEMETRY)) {
        park_aborted(HC_TASK_TELEMETRY);
    }
    (void)hc_tasks_progress_start(HC_TASK_TELEMETRY);
    snapshot.release_us = esp_timer_get_time();
    hc_energy_meter_init(&snapshot.energy, snapshot.release_us);
    bool dirty = true;
    for (;;) {
        if (telemetry_observe_inputs(&snapshot)) dirty = true;
        const uint64_t previous_current = snapshot.current.latest_attempt.sequence;
        if (hc_current_sensor_service(&snapshot.current)) dirty = true;
        if (snapshot.current.latest_attempt.sequence != previous_current) {
            /* Capture the end context after, not before, the final ADC conversion. */
            if (telemetry_observe_inputs(&snapshot)) dirty = true;
            hc_current_sensor_close_context(&snapshot.current);
            hc_energy_meter_accept(&snapshot.energy, &snapshot.current, esp_timer_get_time());
        }
        if (hc_temperature_sensor_service(&snapshot.temperature)) dirty = true;
        const int64_t now = esp_timer_get_time();
        const hc_sensor_quality_t cq = hc_current_quality(&snapshot.current, snapshot.release_us, now);
        const hc_sensor_quality_t tq = hc_temperature_quality(&snapshot.temperature, snapshot.release_us, now);
        if (!hc_quality_equal(cq, snapshot.current.quality) ||
            !hc_quality_equal(tq, snapshot.temperature.quality)) dirty = true;
        snapshot.current.quality = cq;
        snapshot.temperature.quality = tq;
        if (dirty) {
            snapshot.timestamp_us = now;
            /* Acquisition availability only; not functional readiness or Safety authorization. */
            snapshot.telemetry_status = cq.usable && tq.usable ?
                HC_SUBSYSTEM_READY : HC_SUBSYSTEM_DEGRADED;
            if (snapshot.revision != UINT64_MAX) ++snapshot.revision;
            if (hc_snapshots_publish_telemetry(&snapshot)) dirty = false;
            else if (snapshot.publication_errors != UINT32_MAX) ++snapshot.publication_errors;
        }
        (void)hc_tasks_progress_complete(HC_TASK_TELEMETRY);
        wait_notification_for(pdMS_TO_TICKS(HC_TELEMETRY_SERVICE_INTERVAL_MS));
    }
}

void hc_task_input_entry(void *parameters)
{
    (void)parameters;
    if (!acknowledge_release(HC_TASK_INPUT)) park_aborted(HC_TASK_INPUT);
    hc_input_init();
    (void)hc_tasks_progress_start(HC_TASK_INPUT);
    for (;;) {
        hc_input_service();
        (void)hc_tasks_progress_complete(HC_TASK_INPUT);
        wait_notification_for(pdMS_TO_TICKS(HC_INPUT_SERVICE_INTERVAL_MS));
    }
}

void hc_task_monitor_entry(void *parameters)
{
    (void)parameters;
#if HC_SYS_MONITOR_ENABLED
    if (!acknowledge_release(HC_TASK_MONITOR)) {
        park_aborted(HC_TASK_MONITOR);
    }
    hc_system_monitor_run();
    /* Defensive: the collector is intended never to return. */
    hc_tasks_mark_optional_failed(HC_TASK_MONITOR);
    park_aborted(HC_TASK_MONITOR);
#else
    park_aborted(HC_TASK_MONITOR);
#endif
}

void hc_task_render_entry(void *parameters)
{
    (void)parameters;
    if (!hc_tasks_mark_entry_started(HC_TASK_RENDER) ||
        !hc_bootstrap_acknowledge_task(HC_TASK_RENDER) ||
        !hc_bootstrap_wait_prepare(HC_TASK_RENDER)) {
        park_aborted(HC_TASK_RENDER);
    }
    /* The pinned Render task exclusively initializes SPI/DMA before PREPARED.
     * Failure cannot release the startup barrier or enable the LED outputs. */
    const esp_err_t err = hc_led_render_prepare();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Render PREPARE failed: %s", esp_err_to_name(err));
        hc_bootstrap_report_render_prepare_failure();
        park_aborted(HC_TASK_RENDER);
    }
    if (!hc_bootstrap_mark_prepared(HC_TASK_RENDER) ||
        !hc_bootstrap_wait_task_release(HC_TASK_RENDER) ||
        !hc_bootstrap_mark_operation(HC_TASK_RENDER)) {
        hc_led_render_abort();
        park_aborted(HC_TASK_RENDER);
    }
    (void)hc_tasks_progress_start(HC_TASK_RENDER);
    bool seen = false;
    uint32_t last_revision = 0;
    for (;;) {
        /* Peek does not consume the shared latest state. First pass observes
         * the bootstrap state, then only notifications trigger new reads. */
        hc_render_state_t state;
        if (hc_snapshots_peek_render(&state) && state.valid &&
            (!seen || state.revision != last_revision)) {
            seen = true;
            last_revision = state.revision;
            hc_tasks_record_render_revision(last_revision);
        }
        /* Completion, timer and revoke notifications are wake hints. The
         * Render-owned one-shot timer selects the earliest absolute deadline.
         * If the timer fails, admission closes and a bounded fallback services
         * uncertain DMA and publishes diagnostics without busy-spin. */
        (void)hc_led_render_service();
        (void)hc_led_render_arm_wake();
        (void)hc_tasks_progress_complete(HC_TASK_RENDER);
        /* Existing high-resolution wake remains the early trigger. A finite
         * fallback also verifies legitimate idle/static waits. */
        wait_notification_for(pdMS_TO_TICKS(HC_RENDER_PROGRESS_CHECK_US / 1000U));
    }
}
