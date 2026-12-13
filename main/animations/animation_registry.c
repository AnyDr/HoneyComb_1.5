#include <stdbool.h>
#include "animation_registry.h"
#include "static_white.h"
#include "rainbow_wave.h"

/* Only implemented user effects are selectable. System effects are private
 * to the Render engine; reserved IDs are not placeholder descriptors. */
static const hc_animation_descriptor_t *const s_registry[] = {
    &hc_animation_static_white,
    &hc_animation_rainbow_wave,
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
        if (d->snapshot_size > HC_ANIMATION_SNAPSHOT_MAX_BYTES ||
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
