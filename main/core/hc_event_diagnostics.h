#ifndef HC_EVENT_DIAGNOSTICS_H
#define HC_EVENT_DIAGNOSTICS_H

#include "diagnostic_config.h"
#include "hc_types.h"

#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
/* Fixed value records, no formatting or I/O in owners. Monitor drains the
 * ring under the existing task registry lock, outside all protective locks. */
#define HC_EVENT_DIAG_CAPACITY 32U
#define HC_EVENT_DIAG_NOTIFY (1U << 16)

typedef enum {
    HC_EVENT_BUTTON, HC_EVENT_ROTATION, HC_EVENT_MODE,
    HC_EVENT_ADMISSION, HC_EVENT_COMPLETION, HC_EVENT_SETTINGS,
    HC_EVENT_POWER, HC_EVENT_PRESENTATION, HC_EVENT_AUDIO
} hc_event_kind_t;

typedef struct {
    int64_t timestamp_us;
    hc_event_kind_t kind;
    union {
        struct { uint8_t bits, mode; bool active; } button;
        struct { int8_t steps; uint8_t mode; bool eligible; } rotation;
        struct { uint8_t before, after; bool audible; } mode;
        struct {
            uint32_t id;
            int32_t value;
            uint16_t animation, parameter;
            hc_command_source_t source;
            hc_command_operation_t operation;
            hc_command_result_t result;
            bool args_valid;
        } command;
        struct {
            uint64_t revision;
            uint32_t id;
            int32_t before_parameter, after_parameter;
            uint16_t before_effect, after_effect;
            uint8_t before_brightness, after_brightness;
            hc_command_source_t source;
        } settings;
        struct {
            hc_power_context_state_t before, after;
            hc_power_phase_t phase;
            hc_power_output_t gate, oe;
            uint32_t faults;
            bool tx_allowed;
        } power;
        struct {
            uint64_t revision;
            int32_t parameter;
            uint16_t effect;
            uint8_t brightness;
        } presentation;
        struct { hc_feedback_event_t event; bool accepted; } audio;
    } data;
} hc_event_diag_t;

/* Task context only. Best effort; no queue wait, no logger, no new lock. */
bool hc_event_diag_push(const hc_event_diag_t *event);
bool hc_event_diag_take(hc_event_diag_t *event, uint32_t *dropped);

static inline void hc_event_diag_command(hc_event_kind_t kind, const hc_command_t *c,
                                       hc_command_result_t result, int64_t now)
{
    if (!c) return;
    hc_event_diag_t e = {.kind = kind, .timestamp_us = now};
    e.data.command.id = c->identifier;
    e.data.command.source = c->source;
    e.data.command.operation = c->operation;
    e.data.command.result = result;
    e.data.command.args_valid = result != HC_COMMAND_RESULT_INVALID_ARGUMENT;
    if (e.data.command.args_valid) switch (c->operation) {
    case HC_COMMAND_OP_ADJUST_BRIGHTNESS:
    case HC_COMMAND_OP_SET_BRIGHTNESS:
    case HC_COMMAND_OP_STEP_BRIGHTNESS:
    case HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER:
        e.data.command.value = c->args.raw; break;
    case HC_COMMAND_OP_SELECT_ANIMATION:
        e.data.command.animation = c->args.animation_id; break;
    case HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER:
    case HC_COMMAND_OP_SET_ANIMATION_PARAMETER:
        e.data.command.animation = c->args.parameter.animation_id;
        e.data.command.parameter = c->args.parameter.parameter_id;
        e.data.command.value = c->args.parameter.value; break;
    case HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT:
        e.data.command.value = (int32_t)c->args.limit; break;
    default: break;
    }
    (void)hc_event_diag_push(&e);
}
#endif
#endif
