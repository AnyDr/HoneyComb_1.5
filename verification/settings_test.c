#include <assert.h>
#include <stdio.h>
#include "hc_settings.h"
#include "hc_control_policy.h"

static hc_settings_t s;

static hc_command_result_t apply(hc_command_t c, bool expected_limit)
{
    c.source = HC_COMMAND_SOURCE_EC11;
    hc_settings_t candidate = {0};
    bool limit = false;
    hc_command_result_t result = hc_settings_propose(&s, &c, &candidate, &limit);
    if (result == HC_COMMAND_RESULT_ACCEPTED || result == HC_COMMAND_RESULT_NO_CHANGE)
        assert(limit == expected_limit);
    if (result == HC_COMMAND_RESULT_ACCEPTED) s = candidate;
    return result;
}

static void current(uint16_t id, int32_t value, uint8_t brightness)
{
    const hc_animation_descriptor_t *d;
    int32_t actual;
    assert(hc_settings_current(&s, &d, &actual));
    assert(d->id == id && actual == value && s.brightness == brightness);
}

int main(void)
{
    assert(hc_animation_registry_validate() == ESP_OK);
    assert(hc_settings_init(&s));
    current(HC_ANIMATION_STATIC_WHITE, 4000, 38);
    hc_settings_t candidate = {0};
    bool limit = false;
    hc_command_t c = {.source = HC_COMMAND_SOURCE_EC11, .operation = HC_COMMAND_OP_STEP_BRIGHTNESS, .args.raw = 1};
    assert(hc_settings_propose(&s, &c, &candidate, &limit) == HC_COMMAND_RESULT_ACCEPTED);
    assert(s.brightness == 38 && candidate.brightness == 45 && !limit);
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);
    assert(s.brightness == 53);
    c.args.raw = INT32_MIN;
    assert(apply(c, true) == HC_COMMAND_RESULT_ACCEPTED && s.brightness == 0);
    assert(apply(c, true) == HC_COMMAND_RESULT_NO_CHANGE);
    c.args.raw = INT32_MAX;
    assert(apply(c, true) == HC_COMMAND_RESULT_ACCEPTED && s.brightness == 255);
    c.operation = HC_COMMAND_OP_SET_BRIGHTNESS; c.args.raw = 38;
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);
    c.args.raw = 256;
    assert(apply(c, false) == HC_COMMAND_RESULT_INVALID_ARGUMENT);
    c.operation = HC_COMMAND_OP_ADJUST_BRIGHTNESS; c.args.raw = INT32_MIN;
    assert(apply(c, true) == HC_COMMAND_RESULT_ACCEPTED && s.brightness == 0);
    c.args.raw = INT32_MAX;
    assert(apply(c, true) == HC_COMMAND_RESULT_ACCEPTED && s.brightness == 255);
    c.operation = HC_COMMAND_OP_SET_BRIGHTNESS; c.args.raw = 38;
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);

    c.operation = HC_COMMAND_OP_SET_ANIMATION_PARAMETER;
    c.args.parameter.animation_id = HC_ANIMATION_STATIC_WHITE;
    c.args.parameter.parameter_id = HC_ANIMATION_PARAMETER_CCT_K;
    c.args.parameter.value = 4100;
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);
    assert(apply(c, false) == HC_COMMAND_RESULT_NO_CHANGE);
    c.args.parameter.value = 4150;
    assert(apply(c, false) == HC_COMMAND_RESULT_INVALID_ARGUMENT);
    c.args.parameter.parameter_id = HC_ANIMATION_PARAMETER_WAVE_DYNAMICS;
    assert(apply(c, false) == HC_COMMAND_RESULT_UNSUPPORTED);
    c.args.parameter.animation_id = HC_ANIMATION_RAINBOW_WAVE;
    assert(apply(c, false) == HC_COMMAND_RESULT_INVALID_STATE);
    c.operation = HC_COMMAND_OP_NEXT_ANIMATION;
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);
    current(HC_ANIMATION_RAINBOW_WAVE, 17, 38);
    c.operation = HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER; c.args.raw = 3;
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);
    current(HC_ANIMATION_RAINBOW_WAVE, 20, 38);
    c.operation = HC_COMMAND_OP_PREVIOUS_ANIMATION;
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);
    current(HC_ANIMATION_STATIC_WHITE, 4100, 38);
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);
    current(HC_ANIMATION_RAINBOW_WAVE, 20, 38);
    c.operation = HC_COMMAND_OP_SELECT_ANIMATION; c.args.animation_id = HC_ANIMATION_NIGHT_SKY;
    assert(apply(c, false) == HC_COMMAND_RESULT_UNSUPPORTED);
    c.args.animation_id = HC_ANIMATION_RAINBOW_WAVE;
    assert(apply(c, false) == HC_COMMAND_RESULT_NO_CHANGE);
    c.operation = HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT; c.args.limit = HC_COMMAND_LIMIT_MIN;
    assert(apply(c, true) == HC_COMMAND_RESULT_ACCEPTED);
    current(HC_ANIMATION_RAINBOW_WAVE, 0, 38);
    c.operation = HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER; c.args.raw = INT32_MAX;
    assert(apply(c, true) == HC_COMMAND_RESULT_ACCEPTED);
    current(HC_ANIMATION_RAINBOW_WAVE, 34, 38);
    c.args.raw = INT32_MIN;
    assert(apply(c, true) == HC_COMMAND_RESULT_ACCEPTED);
    assert(hc_settings_init(&s));
    current(HC_ANIMATION_STATIC_WHITE, 4000, 38);
    c.operation = HC_COMMAND_OP_NEXT_ANIMATION;
    assert(apply(c, false) == HC_COMMAND_RESULT_ACCEPTED);
    current(HC_ANIMATION_RAINBOW_WAVE, 17, 38);

    /* All raw positions and extreme step requests stay bounded; compare
     * the existing fixed-grid helper against a direct reference. */
    for (unsigned raw = 0; raw <= 255U; ++raw) {
        for (int step = -36; step <= 36; ++step) {
            uint8_t expected = (uint8_t)raw;
            for (int n = 0; n < (step < 0 ? -step : step); ++n) {
                if (step > 0) {
                    for (unsigned i = 0; i <= 34U; ++i) {
                        unsigned v = (255U * i + 17U) / 34U;
                        if (v > expected) { expected = (uint8_t)v; break; }
                    }
                } else {
                    for (int i = 34; i >= 0; --i) {
                        unsigned v = (255U * (unsigned)i + 17U) / 34U;
                        if (v < expected) { expected = (uint8_t)v; break; }
                    }
                }
            }
            assert(hc_brightness_step((uint8_t)raw, step) == expected);
        }
    }
    puts("PASS: settings proposals, per-effect retention, limits, source validation, 18688 grid cases");
    return 0;
}
