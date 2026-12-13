#include "hc_input.h"
#include "hc_encoder.h"
#include "hc_vc02.h"
#include "hc_buzzer.h"
#include "hc_commands.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "hc_tasks.h"
#include "hc_event_diagnostics.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *const TAG = "HC_INPUT";
enum { MODE_BRIGHTNESS, MODE_ANIMATION, MODE_PARAMETER };
static const uint8_t s_click_modes[3][2] = {
    {MODE_ANIMATION, MODE_PARAMETER},
    {MODE_BRIGHTNESS, MODE_PARAMETER},
    {MODE_ANIMATION, MODE_BRIGHTNESS},
};
static const hc_buzzer_event_t s_mode_notes[3] = {
    HC_BUZZER_MODE_BRIGHTNESS, HC_BUZZER_MODE_ANIMATION, HC_BUZZER_MODE_PARAMETER
};
static hc_input_metrics_t s_metrics;
static bool s_epoch_valid, s_context_valid;
static uint32_t s_generation, s_identifier;
static uint64_t s_epoch;
static uint64_t s_context_revision;
static int64_t s_input_epoch_us, s_last_interaction_us;

static void increment(uint32_t *value) { if (*value != UINT32_MAX) ++*value; }

static void submit(hc_command_operation_t op, int32_t raw, int64_t event_us)
{
    if (s_identifier == UINT32_MAX) {
        increment(&s_metrics.local_rejected);
        return;
    }
    const hc_command_t c = {.source = HC_COMMAND_SOURCE_EC11,
        .origin = HC_COMMAND_ORIGIN_MANUAL, .identifier = ++s_identifier,
        .operation = op, .args.raw = raw, .timestamp_us = event_us,
        .emergency_generation = s_generation, .admission_epoch = s_epoch};
    s_metrics.last_identifier = c.identifier;
    s_metrics.last_admission = hc_commands_submit(&c);
    s_metrics.last_admission_valid = true;
    if (s_metrics.last_admission == HC_COMMAND_RESULT_ACCEPTED)
        increment(&s_metrics.local_accepted);
    else increment(&s_metrics.local_rejected);
    /* No sound at FIFO admission. Control owns transition-start and result feedback. */
}

static void set_mode(uint8_t mode, int64_t now, bool audible)
{
    if (s_metrics.mode == mode) return;
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
    (void)hc_event_diag_push(&(hc_event_diag_t){.timestamp_us = now, .kind = HC_EVENT_MODE,
        .data.mode = {.before = s_metrics.mode, .after = mode, .audible = audible}});
#endif
    s_metrics.mode = mode;
    s_input_epoch_us = now;
    hc_encoder_cancel_clicks();
    if (audible) (void)hc_buzzer_request(s_mode_notes[mode]);
}

static void service_encoder(const hc_emergency_state_t *e, int64_t now)
{
    hc_control_state_t control;
    const bool known = hc_snapshots_get_control(&control) && control.valid &&
        control.measurement_context.valid;
    const bool active = known && !e->latched &&
        control.measurement_context.power_state == HC_CONTEXT_ACTIVE;
    if (known && (!s_context_valid ||
        control.measurement_context.power_context_revision != s_context_revision)) {
        s_context_valid = true;
        s_context_revision = control.measurement_context.power_context_revision;
        s_input_epoch_us = now;
        hc_encoder_cancel_clicks();
        if (control.measurement_context.power_state == HC_CONTEXT_STANDBY)
            set_mode(MODE_BRIGHTNESS, now, false);
    }
    if (e->latched) set_mode(MODE_BRIGHTNESS, now, false);
    if (!active) hc_encoder_cancel_clicks();
    const uint8_t events = hc_encoder_poll_button();
    if (events) {
        increment(&s_metrics.button_events);
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
        (void)hc_event_diag_push(&(hc_event_diag_t){.timestamp_us = now, .kind = HC_EVENT_BUTTON,
            .data.button = {.bits = events, .mode = s_metrics.mode, .active = active}});
#endif
    }
    if (events & HC_ENCODER_POWER_TOGGLE) {
        submit(HC_COMMAND_OP_POWER_TOGGLE, 0, hc_encoder_gesture_start_us());
        s_last_interaction_us = now;
    } else if (active) {
        if (events & (HC_ENCODER_BUTTON_PRESS | HC_ENCODER_BUTTON_RELEASE))
            s_last_interaction_us = now;
        if (events & HC_ENCODER_DOUBLE_CLICK)
            set_mode(s_click_modes[s_metrics.mode][1], now, true);
        else if (events & HC_ENCODER_SINGLE_CLICK)
            set_mode(s_click_modes[s_metrics.mode][0], now, true);
    }
    for (unsigned i = 0; i < HC_ENCODER_EVENTS_PER_POLL; ++i) {
        hc_encoder_rotation_event_t event;
        if (!hc_encoder_read_rotation(&event)) break;
#if HC_ENCODER_RAW_AB_LOG
        ESP_LOGI(TAG, "AB=%u->%u transition=%d step=%d invalid=%u",
            (unsigned)event.previous_ab, (unsigned)event.ab, (int)event.transition,
            (int)event.steps, (unsigned)event.invalid);
#endif
        if (event.invalid) increment(&s_metrics.invalid_transitions);
        if (event.steps != 1 && event.steps != -1) continue;
        increment(&s_metrics.steps);
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
        (void)hc_event_diag_push(&(hc_event_diag_t){.timestamp_us = event.time_us, .kind = HC_EVENT_ROTATION,
            .data.rotation = {.steps = event.steps, .mode = s_metrics.mode,
                              .eligible = active && event.time_us > s_input_epoch_us}});
#endif
        if (!active || event.time_us <= s_input_epoch_us) continue;
        switch (s_metrics.mode) {
        case MODE_BRIGHTNESS:
            submit(HC_COMMAND_OP_STEP_BRIGHTNESS, event.steps, event.time_us);
            break;
        case MODE_ANIMATION:
            submit(event.steps > 0 ? HC_COMMAND_OP_NEXT_ANIMATION :
                HC_COMMAND_OP_PREVIOUS_ANIMATION, 0, event.time_us);
            break;
        case MODE_PARAMETER:
            submit(HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER, event.steps, event.time_us);
            break;
        default: break;
        }
        s_last_interaction_us = now;
    }
    const uint32_t dropped = hc_encoder_take_dropped_events();
    s_metrics.dropped_events = dropped > UINT32_MAX - s_metrics.dropped_events ?
        UINT32_MAX : s_metrics.dropped_events + dropped;
    if (active && now >= s_last_interaction_us &&
        now - s_last_interaction_us >= HC_UI_INACTIVITY_US)
        set_mode(MODE_BRIGHTNESS, now, false);
}

void hc_input_init(void)
{
    const int64_t now = esp_timer_get_time();
    s_input_epoch_us = s_last_interaction_us = now;
    s_metrics.encoder_error = hc_encoder_init();
    s_metrics.encoder_available = s_metrics.encoder_error == ESP_OK;
    s_metrics.voice_error = hc_vc02_init();
    s_metrics.voice_available = s_metrics.voice_error == ESP_OK;
    s_metrics.buzzer_error = hc_buzzer_init();
    s_metrics.buzzer_available = s_metrics.buzzer_error == ESP_OK;
    ESP_LOGI(TAG, "EC11=%d VC02=%d Buzzer=%d; interfaces only, physical presence unknown",
        (int)s_metrics.encoder_error, (int)s_metrics.voice_error, (int)s_metrics.buzzer_error);
}

void hc_input_service(void)
{
    const int64_t now = esp_timer_get_time();
    hc_emergency_state_t e;
    if (now >= 0 && hc_emergency_get(&e)) {
        if (!s_epoch_valid || e.admission_epoch != s_epoch) {
            if (s_metrics.encoder_available && (s_epoch_valid || e.generation != 0))
                hc_encoder_rearm_after_trip();
            s_input_epoch_us = now;
            s_generation = e.generation;
            s_epoch = e.admission_epoch;
            s_epoch_valid = true;
            if (e.latched && hc_buzzer_request_emergency_event(e.timestamp_us)) {
                s_metrics.alarm_event_valid = true;
                s_metrics.alarm_event_us = e.timestamp_us;
            }
        }
        if (s_metrics.encoder_available) service_encoder(&e, now);
        hc_vc02_service(now, s_generation, s_epoch);
    } else {
        /* No trustworthy emergency epoch: do not admit local actions. */
        s_epoch_valid = false;
    }
    hc_input_feedback_t feedback;
    if (hc_tasks_take_feedback(&feedback, &s_metrics.feedback_dropped) &&
        feedback.event != HC_FEEDBACK_NONE) {
        increment(&s_metrics.feedback_taken);
        hc_emergency_state_t latest;
        bool accepted = false;
        if (s_epoch_valid && hc_emergency_get(&latest) && !latest.latched &&
            feedback.epoch == s_epoch && feedback.epoch == latest.admission_epoch) {
            switch (feedback.event) {
            case HC_FEEDBACK_ROTATION: accepted = hc_buzzer_request(HC_BUZZER_ROTATION); break;
            case HC_FEEDBACK_LIMIT: accepted = hc_buzzer_request(HC_BUZZER_LIMIT_REACHED); break;
            case HC_FEEDBACK_ACTIVE: accepted = hc_buzzer_request(HC_BUZZER_ACTIVE); break;
            case HC_FEEDBACK_STANDBY: accepted = hc_buzzer_request(HC_BUZZER_STANDBY); break;
            default: break;
            }
        }
        increment(accepted ? &s_metrics.feedback_accepted : &s_metrics.feedback_rejected);
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
        (void)hc_event_diag_push(&(hc_event_diag_t){.timestamp_us = esp_timer_get_time(), .kind = HC_EVENT_AUDIO,
            .data.audio = {.event = feedback.event, .accepted = accepted}});
#endif
    }
    hc_buzzer_service();
    hc_buzzer_emergency_status_t alarm;
    if (hc_buzzer_get_emergency_status(now, &alarm) == ESP_OK) {
        s_metrics.alarm_active = alarm.active;
        s_metrics.buzzer_available = alarm.available;
        s_metrics.buzzer_error = alarm.last_error;
    }
    hc_vc02_metrics_t voice;
    hc_vc02_get_metrics(&voice);
    s_metrics.voice_available = voice.available;
    s_metrics.voice_error = voice.last_error;
    s_metrics.voice_valid = voice.valid_frames;
    s_metrics.voice_invalid = voice.invalid_frames;
    s_metrics.voice_unknown = voice.unknown_frames;
    s_metrics.voice_errors = voice.uart_errors;
    s_metrics.voice_flushes = voice.flushes;
    s_metrics.voice_accepted = voice.accepted;
    s_metrics.voice_rejected = voice.rejected;
    s_metrics.voice_frame_seen = voice.frame_seen;
    s_metrics.voice_last_frame_us = voice.last_frame_us;
    s_metrics.voice_last_id = voice.last_id;
    s_metrics.voice_last_identifier = voice.last_identifier;
    s_metrics.voice_last_admission = voice.last_admission;
    s_metrics.voice_last_admission_valid = voice.last_command_valid;
    s_metrics.timestamp_us = now;
    s_metrics.valid = now >= 0;
    (void)hc_tasks_publish_input_metrics(&s_metrics);
    const bool all = s_metrics.encoder_available && s_metrics.voice_available && s_metrics.buzzer_available;
    const bool any = s_metrics.encoder_available || s_metrics.voice_available || s_metrics.buzzer_available;
    (void)hc_tasks_mark_input_status(all ? HC_SUBSYSTEM_READY :
        any ? HC_SUBSYSTEM_DEGRADED : HC_SUBSYSTEM_FAILED);
}
