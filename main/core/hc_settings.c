#include "hc_settings.h"
#include "hc_control_policy.h"

static bool valid_value(const hc_animation_parameter_descriptor_t *p, int32_t value)
{
    return p && p->step > 0 && value >= p->minimum && value <= p->maximum &&
        ((int64_t)value - p->minimum) % p->step == 0;
}

bool hc_settings_current(const hc_settings_t *s,
    const hc_animation_descriptor_t **descriptor, int32_t *value)
{
    if (!s || !descriptor || !value || !s->count ||
        s->count > HC_ANIMATION_REGISTRY_CAPACITY || s->selected >= s->count)
        return false;
    const hc_animation_descriptor_t *d;
    if (hc_animation_registry_at(s->selected, &d) != ESP_OK ||
        d->parameter_count != 1U || !valid_value(d->parameters, s->values[s->selected]))
        return false;
    *descriptor = d;
    *value = s->values[s->selected];
    return true;
}

bool hc_settings_init(hc_settings_t *s)
{
    if (!s) return false;
    size_t count;
    if (hc_animation_registry_count(&count) != ESP_OK ||
        !count || count > HC_ANIMATION_REGISTRY_CAPACITY) return false;
    hc_settings_t initial = {.count = (uint8_t)count, .brightness = HC_CONTROL_DEFAULT_BRIGHTNESS};
    bool found = false;
    for (size_t i = 0; i < count; ++i) {
        const hc_animation_descriptor_t *d;
        if (hc_animation_registry_at(i, &d) != ESP_OK || d->parameter_count != 1U ||
            !d->parameters || !valid_value(d->parameters, d->parameters[0].default_value))
            return false;
        initial.values[i] = d->parameters[0].default_value;
        if (d->id == HC_CONTROL_DEFAULT_ANIMATION_ID) {
            if (initial.values[i] != HC_CONTROL_DEFAULT_CCT_K) return false;
            initial.selected = (uint8_t)i;
            found = true;
        }
    }
    if (!found) return false;
    *s = initial;
    return true;
}

static int32_t adjust_parameter(const hc_animation_parameter_descriptor_t *p,
    int32_t old, int32_t steps, bool *limit)
{
    /* Work in grid positions: no overflow with signed int32 input, and
     * modulo a position count always preserves the descriptor's step grid.
     * V1.0 diagnostic WRAP uses step=1, so its behavior is unchanged. */
    const int64_t last = ((int64_t)p->maximum - p->minimum) / p->step;
    int64_t n = ((int64_t)old - p->minimum) / p->step + steps;
    if (p->behavior == HC_ANIMATION_PARAMETER_WRAP) {
        n %= last + 1;
        if (n < 0) n += last + 1;
    } else {
        if (n < 0) n = 0;
        if (n > last) n = last;
        *limit = (steps < 0 && n == 0) || (steps > 0 && n == last);
    }
    return (int32_t)((int64_t)p->minimum + n * p->step);
}

hc_command_result_t hc_settings_propose(const hc_settings_t *s,
    const hc_command_t *c, hc_settings_t *candidate, bool *limit)
{
    if (!s || !candidate || candidate == s || !limit || !hc_command_valid(c))
        return HC_COMMAND_RESULT_INVALID_ARGUMENT;
    const hc_animation_descriptor_t *d;
    int32_t old;
    if (!hc_settings_current(s, &d, &old)) return HC_COMMAND_RESULT_FAILED;
    hc_settings_t next = *s;
    bool boundary = false;
    switch (c->operation) {
    case HC_COMMAND_OP_ADJUST_BRIGHTNESS:
    case HC_COMMAND_OP_STEP_BRIGHTNESS:
        next.brightness = c->operation == HC_COMMAND_OP_ADJUST_BRIGHTNESS ?
            hc_brightness_adjust(s->brightness, c->args.raw) :
            hc_brightness_step(s->brightness, c->args.raw);
        boundary = (c->args.raw < 0 && next.brightness == 0) ||
                   (c->args.raw > 0 && next.brightness == UINT8_MAX);
        break;
    case HC_COMMAND_OP_SET_BRIGHTNESS:
        next.brightness = (uint8_t)c->args.raw;
        boundary = next.brightness == 0 || next.brightness == UINT8_MAX;
        break;
    case HC_COMMAND_OP_SELECT_ANIMATION: {
        bool found = false;
        for (size_t i = 0; i < s->count; ++i) {
            const hc_animation_descriptor_t *entry;
            if (hc_animation_registry_at(i, &entry) != ESP_OK) return HC_COMMAND_RESULT_FAILED;
            if (entry->id == c->args.animation_id) {
                next.selected = (uint8_t)i;
                found = true;
                break;
            }
        }
        if (!found) return HC_COMMAND_RESULT_UNSUPPORTED;
        break;
    }
    case HC_COMMAND_OP_NEXT_ANIMATION:
        next.selected = (uint8_t)((s->selected + 1U) % s->count);
        break;
    case HC_COMMAND_OP_PREVIOUS_ANIMATION:
        next.selected = (uint8_t)((s->selected + s->count - 1U) % s->count);
        break;
    case HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER:
    case HC_COMMAND_OP_SET_ANIMATION_PARAMETER:
    case HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER:
    case HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT: {
        const hc_animation_parameter_descriptor_t *p = d->parameters;
        const bool addressed = c->operation == HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER ||
                               c->operation == HC_COMMAND_OP_SET_ANIMATION_PARAMETER;
        if (addressed) {
            if (c->args.parameter.animation_id != d->id) {
                const hc_animation_descriptor_t *other;
                return hc_animation_registry_find(c->args.parameter.animation_id, &other) == ESP_OK ?
                    HC_COMMAND_RESULT_INVALID_STATE : HC_COMMAND_RESULT_UNSUPPORTED;
            }
            if (c->args.parameter.parameter_id != p->id) return HC_COMMAND_RESULT_UNSUPPORTED;
        }
        int32_t value;
        if (c->operation == HC_COMMAND_OP_SET_ANIMATION_PARAMETER) {
            value = c->args.parameter.value;
            if (!valid_value(p, value)) return HC_COMMAND_RESULT_INVALID_ARGUMENT;
            boundary = value == p->minimum || value == p->maximum;
        } else if (c->operation == HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT) {
            value = c->args.limit == HC_COMMAND_LIMIT_MIN ? p->minimum : p->maximum;
            boundary = true;
        } else {
            value = adjust_parameter(p, old, addressed ? c->args.parameter.value : c->args.raw,
                                     &boundary);
        }
        next.values[s->selected] = value;
        break;
    }
    default:
        return HC_COMMAND_RESULT_UNSUPPORTED;
    }

    *limit = boundary;
    if (next.brightness == s->brightness && next.selected == s->selected &&
        next.values[s->selected] == old) return HC_COMMAND_RESULT_NO_CHANGE;
    *candidate = next;
    return HC_COMMAND_RESULT_ACCEPTED;
}
