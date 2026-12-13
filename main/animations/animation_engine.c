#include "animation_engine.h"
#include "system_transition_config.h"
#include "power_config.h"

_Static_assert(HC_SYSTEM_ON_CIRCLE_US + HC_SYSTEM_ON_FLASH_US +
               HC_SYSTEM_ON_BLEND_US == HC_POWER_ON_VISUAL_US &&
               HC_SYSTEM_OFF_BLEND_US + HC_SYSTEM_OFF_FLASH_US +
               HC_SYSTEM_OFF_CIRCLE_US == HC_POWER_OFF_VISUAL_US,
               "Visual durations must match the approved power phase budgets");

static const hc_animation_descriptor_t *s_active;
static bool s_ready;
static int64_t s_elapsed_us;

static bool valid_value(const hc_animation_descriptor_t *d, int32_t value)
{
    const hc_animation_parameter_descriptor_t *p = d->parameters;
    return value >= p->minimum && value <= p->maximum &&
        ((int64_t)value - p->minimum) % p->step == 0;
}

esp_err_t hc_animation_engine_init(void)
{
    s_ready = false;
    s_active = NULL;
    esp_err_t err = hc_animation_registry_validate();
    if (err != ESP_OK) return err;
    err = hc_system_transition_init_geometry();
    if (err == ESP_OK) s_ready = true;
    return err;
}

esp_err_t hc_animation_engine_activate(hc_animation_id_t id, int32_t value)
{
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    const hc_animation_descriptor_t *d;
    esp_err_t err = hc_animation_registry_find(id, &d);
    if (err != ESP_OK) return err;
    if (!valid_value(d, value)) return ESP_ERR_INVALID_ARG;
    if (d->activate) {
        err = d->activate(value, 0);
        if (err != ESP_OK) return err;
    }
    s_active = d;
    s_elapsed_us = 0;
    return ESP_OK;
}

esp_err_t hc_animation_engine_render(hc_led_frame_t *frame, int32_t value,
    int64_t elapsed, uint8_t brightness, hc_animation_frame_snapshot_t *pose)
{
    if (!frame || !pose || elapsed < 0) return ESP_ERR_INVALID_ARG;
    if (!s_ready || !s_active) return ESP_ERR_INVALID_STATE;
    if (elapsed < s_elapsed_us || !valid_value(s_active, value)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = s_active->render(frame->grb, HC_LED_PIXEL_COUNT, &value, 1U, elapsed);
    if (err != ESP_OK) return err;
    hc_animation_frame_snapshot_t copy = {
        .animation_id = s_active->id, .parameter_id = s_active->primary_parameter_id,
        .parameter_value = value, .elapsed_us = elapsed, .brightness = brightness,
        .effect_pose_size = s_active->snapshot_size,
        .full_frame_snapshot = s_active->full_frame_snapshot,
    };
    if (s_active->capture) {
        err = s_active->capture(copy.effect_pose, copy.effect_pose_size);
        if (err != ESP_OK) return err;
    }
    s_elapsed_us = elapsed;
    *pose = copy;
    return ESP_OK;
}

esp_err_t hc_animation_engine_render_frozen(hc_led_frame_t *frame,
    const hc_animation_frame_snapshot_t *pose)
{
    if (!frame || !pose || pose->elapsed_us < 0) return ESP_ERR_INVALID_ARG;
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    const hc_animation_descriptor_t *d;
    esp_err_t err = hc_animation_registry_find(pose->animation_id, &d);
    if (err != ESP_OK) return err;
    if (pose->parameter_id != d->primary_parameter_id ||
        pose->effect_pose_size != d->snapshot_size ||
        !valid_value(d, pose->parameter_value) ||
        pose->full_frame_snapshot != d->full_frame_snapshot) return ESP_ERR_INVALID_ARG;
    /* Never try to reconstruct a mutable simulation by advancing it. */
    if (d->full_frame_snapshot) return ESP_ERR_INVALID_STATE;
    if (d->render_frozen)
        return d->render_frozen(frame->grb, HC_LED_PIXEL_COUNT,
                                pose->effect_pose, pose->effect_pose_size);
    return d->render(frame->grb, HC_LED_PIXEL_COUNT, &pose->parameter_value, 1U, pose->elapsed_us);
}

esp_err_t hc_animation_engine_render_transition_with_frame(hc_led_frame_t *frame,
    const hc_system_transition_frame_t *transition,
    const hc_animation_frame_snapshot_t *source, const hc_led_frame_t *source_frame,
    uint8_t *brightness)
{
    if (!frame || !transition || !brightness) return ESP_ERR_INVALID_ARG;
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    uint8_t raw;
    esp_err_t err = hc_system_transition_brightness(transition, &raw);
    if (err != ESP_OK) return err;
    if (!transition->power_on && transition->stage == HC_SYSTEM_TRANSITION_BLEND) {
        if (!source || source->brightness != transition->source_brightness)
            return ESP_ERR_INVALID_ARG;
        if (source->full_frame_snapshot) {
            const hc_animation_descriptor_t *d;
            if (!source_frame || source->elapsed_us < 0 ||
                hc_animation_registry_find(source->animation_id, &d) != ESP_OK ||
                !d->full_frame_snapshot || source->effect_pose_size != 0U ||
                source->parameter_id != d->primary_parameter_id ||
                !valid_value(d, source->parameter_value)) return ESP_ERR_INVALID_ARG;
            *frame = *source_frame;
        } else {
            if (source_frame) return ESP_ERR_INVALID_ARG;
            err = hc_animation_engine_render_frozen(frame, source);
            if (err != ESP_OK) return err;
        }
    }
    err = hc_system_transition_render(frame->grb, HC_LED_PIXEL_COUNT, transition);
    if (err == ESP_OK) *brightness = raw;
    return err;
}

esp_err_t hc_animation_engine_render_transition(hc_led_frame_t *frame,
    const hc_system_transition_frame_t *transition,
    const hc_animation_frame_snapshot_t *source, uint8_t *brightness)
{
    return hc_animation_engine_render_transition_with_frame(frame, transition, source, NULL, brightness);
}

static uint16_t progress(int64_t elapsed, int64_t duration)
{
    if (elapsed >= duration) return UINT16_MAX;
    return (uint16_t)((uint64_t)elapsed * UINT16_MAX / (uint64_t)duration);
}

esp_err_t hc_animation_engine_transition_at(bool on, int64_t elapsed,
    uint8_t working, uint8_t source, hc_system_transition_frame_t *out)
{
    if (!out || elapsed < 0) return ESP_ERR_INVALID_ARG;
    const int64_t first = on ? HC_SYSTEM_ON_CIRCLE_US : HC_SYSTEM_OFF_BLEND_US;
    const int64_t flash = on ? HC_SYSTEM_ON_FLASH_US : HC_SYSTEM_OFF_FLASH_US;
    const int64_t last = on ? HC_SYSTEM_ON_BLEND_US : HC_SYSTEM_OFF_CIRCLE_US;
    hc_system_transition_frame_t f = {.power_on = on, .working_brightness = working,
                                      .source_brightness = source};
    if (elapsed < first) {
        f.stage = on ? HC_SYSTEM_TRANSITION_CIRCLE : HC_SYSTEM_TRANSITION_BLEND;
        f.progress = progress(elapsed, first);
    } else if (elapsed - first < flash) {
        f.stage = HC_SYSTEM_TRANSITION_FLASH;
        f.progress = progress(elapsed - first, flash);
    } else {
        f.stage = on ? HC_SYSTEM_TRANSITION_BLEND : HC_SYSTEM_TRANSITION_CIRCLE;
        f.progress = progress(elapsed - first - flash, last);
    }
    *out = f;
    return ESP_OK;
}
