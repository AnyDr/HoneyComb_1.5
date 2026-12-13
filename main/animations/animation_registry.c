#include <stdbool.h>
#include "animation_config.h"
#include "animation_registry.h"
#if HC_ENABLE_FIRE_SIMULATION
#include "fire_simulation.h"
#endif
#include "procedural_effects.h"
#include "static_white.h"
#if HC_ENABLE_DIAG_PROGRESSIVE_FILL
#include "progressive_fill.h"
#endif
#include "rainbow_wave.h"
#if HC_ENABLE_NIGHT_SKY
#include "night_sky.h"
#endif
#if HC_ENABLE_FLAME
#include "flame.h"
#endif
#if HC_ENABLE_RED_ALERT
#include "red_alert.h"
#endif
#if HC_ENABLE_THREE_BODIES
#include "three_bodies.h"
#endif
#if HC_ENABLE_WATERFALL
#include "waterfall.h"
#endif
#if HC_ENABLE_LAVA_LAMP
#include "lava_lamp.h"
#endif
#if HC_ENABLE_CHAOS
#include "chaos.h"
#endif
#if HC_ENABLE_AURORA
#include "aurora.h"
#endif
#if HC_ENABLE_RIPPLE
#include "ripple.h"
#endif
#if HC_ENABLE_ECLIPSE
#include "eclipse.h"
#endif
#if HC_ENABLE_HEX_PULSE
#include "hex_pulse.h"
#endif
#if HC_ENABLE_METEOR
#include "meteor.h"
#endif
#if HC_ENABLE_MATRIX
#include "matrix.h"
#endif

/* Only enabled implemented descriptors are selectable; system effects remain
 * private to the Render engine. Preserve V1.0 order and stable IDs. */
static const hc_animation_descriptor_t *const s_registry[] = {
    &hc_animation_static_white,
#if HC_ENABLE_DIAG_PROGRESSIVE_FILL
    &hc_animation_diag_progressive_fill,
#endif
    &hc_animation_rainbow_wave,
#if HC_ENABLE_NIGHT_SKY
    &hc_animation_night_sky,
#endif
#if HC_ENABLE_FLAME
    &hc_animation_flame,
#endif
#if HC_ENABLE_RED_ALERT
    &hc_animation_red_alert,
#endif
#if HC_ENABLE_THREE_BODIES
    &hc_animation_three_bodies,
#endif
#if HC_ENABLE_WATERFALL
    &hc_animation_waterfall,
#endif
#if HC_ENABLE_LAVA_LAMP
    &hc_animation_lava_lamp,
#endif
#if HC_ENABLE_CHAOS
    &hc_animation_chaos,
#endif
#if HC_ENABLE_AURORA
    &hc_animation_aurora,
#endif
#if HC_ENABLE_RIPPLE
    &hc_animation_ripple,
#endif
#if HC_ENABLE_ECLIPSE
    &hc_animation_eclipse,
#endif
#if HC_ENABLE_HEX_PULSE
    &hc_animation_hex_pulse,
#endif
#if HC_ENABLE_METEOR
    &hc_animation_meteor,
#endif
#if HC_ENABLE_MATRIX
    &hc_animation_matrix,
#endif
#if HC_ENABLE_FIRE_SIMULATION
    &hc_animation_fire_simulation,
#endif
#if HC_ENABLE_SNOW_FALL
    &hc_animation_snow_fall,
#endif
#if HC_ENABLE_CONFETTI
    &hc_animation_confetti,
#endif
#if HC_ENABLE_HEXAGONAL_WAVES
    &hc_animation_hexagonal_waves,
#endif
#if HC_ENABLE_GLITTER_RAINBOW
    &hc_animation_glitter_rainbow,
#endif
};

#define REGISTRY_COUNT (sizeof(s_registry) / sizeof(s_registry[0]))
_Static_assert(REGISTRY_COUNT > 0 && REGISTRY_COUNT <= HC_ANIMATION_REGISTRY_CAPACITY, "Invalid registry capacity");

esp_err_t hc_animation_registry_validate(void)
{
    for (size_t i = 0; i < REGISTRY_COUNT; ++i) {
        const hc_animation_descriptor_t *d = s_registry[i];
        if (!d || !d->id || !d->name || !d->name[0] || !d->render ||
            d->parameter_count != 1U || !d->parameters ||
            (d->frame_interval_us && d->frame_interval_us < 33333U))
            return ESP_ERR_INVALID_STATE;
        const hc_animation_parameter_descriptor_t *p = d->parameters;
        if (!p->id || p->id != d->primary_parameter_id || !p->name ||
            !p->name[0] || !p->units || p->minimum > p->maximum ||
            p->default_value < p->minimum || p->default_value > p->maximum ||
            p->step <= 0 ||
            ((int64_t)p->maximum - p->minimum) % p->step ||
            ((int64_t)p->default_value - p->minimum) % p->step ||
            (p->behavior != HC_ANIMATION_PARAMETER_CLAMP &&
             p->behavior != HC_ANIMATION_PARAMETER_WRAP))
            return ESP_ERR_INVALID_STATE;
        if (d->full_frame_snapshot) {
            if (!d->activate || !d->frame_interval_us || d->snapshot_size ||
                d->capture || d->render_frozen) return ESP_ERR_INVALID_STATE;
        } else if (d->snapshot_size > HC_ANIMATION_SNAPSHOT_MAX_BYTES ||
            (d->snapshot_size && (!d->activate || !d->capture || !d->render_frozen)) ||
            (!d->snapshot_size && (d->activate || d->capture || d->render_frozen)) ||
            (d->frame_interval_us && !d->snapshot_size))
            return ESP_ERR_INVALID_STATE;
        for (size_t j = 0; j < i; ++j)
            if (s_registry[j]->id == d->id) return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t hc_animation_registry_count(size_t *out_count)
{
    if (!out_count) return ESP_ERR_INVALID_ARG;
    *out_count = REGISTRY_COUNT;
    return ESP_OK;
}

esp_err_t hc_animation_registry_at(size_t index, const hc_animation_descriptor_t **out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    if (index >= REGISTRY_COUNT) return ESP_ERR_NOT_FOUND;
    *out = s_registry[index];
    return ESP_OK;
}

esp_err_t hc_animation_registry_find(hc_animation_id_t id, const hc_animation_descriptor_t **out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < REGISTRY_COUNT; ++i) {
        if (s_registry[i]->id == id) {
            *out = s_registry[i];
            return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FOUND;
}
