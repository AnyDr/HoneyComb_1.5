#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "animation_engine.h"

static hc_led_frame_t a, b;
static hc_animation_frame_snapshot_t first, latest;

int main(void)
{
    assert(hc_animation_engine_init() == ESP_OK);
    size_t count = 0;
    assert(hc_animation_registry_count(&count) == ESP_OK && count == 2U);
    const hc_animation_descriptor_t *d;
    assert(hc_animation_registry_at(0, &d) == ESP_OK &&
           d->id == HC_ANIMATION_STATIC_WHITE && d->frame_interval_us == 0);
    assert(hc_animation_registry_find(HC_ANIMATION_NIGHT_SKY, &d) == ESP_ERR_NOT_FOUND);
    assert(hc_animation_engine_activate(HC_ANIMATION_STATIC_WHITE, 4000) == ESP_OK);
    assert(hc_animation_engine_render(&a, 2700, 0, 38, &first) == ESP_OK);
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        assert(a.grb[3U*i] == 207 && a.grb[3U*i+1U] == 255 && a.grb[3U*i+2U] == 24);
    }
    assert(hc_animation_engine_render(&b, 2750, 0, 38, &latest) == ESP_ERR_INVALID_ARG);
    assert(hc_animation_engine_render_frozen(&b, &first) == ESP_OK &&
           memcmp(&a, &b, sizeof(a)) == 0);

    assert(hc_animation_engine_activate(HC_ANIMATION_RAINBOW_WAVE, 17) == ESP_OK);
    assert(hc_animation_engine_render(&a, 17, 100000, 38, &first) == ESP_OK);
    assert(first.effect_pose_size == 12U);
    assert(hc_animation_engine_render(&b, 34, 150000, 90, &latest) == ESP_OK);
    assert(hc_animation_engine_render(&b, 0, 250000, 20, &latest) == ESP_OK);
    assert(hc_animation_engine_render(&b, 0, 700000, 20, &latest) == ESP_OK);
    assert(hc_animation_engine_render_frozen(&b, &first) == ESP_OK &&
           memcmp(&a, &b, sizeof(a)) == 0);
    assert(hc_animation_engine_render(&b, 0, 699999, 20, &latest) == ESP_ERR_INVALID_ARG);
    assert(hc_animation_engine_render(&b, 0, INT64_MAX, 20, &latest) == ESP_OK);
    assert(hc_animation_engine_activate(HC_ANIMATION_RAINBOW_WAVE, 17) == ESP_OK);
    assert(hc_animation_engine_render(&b, 17, 100000, 38, &latest) == ESP_OK &&
           memcmp(&a, &b, sizeof(a)) == 0);

    hc_system_transition_frame_t f;
    uint8_t brightness;
    assert(hc_animation_engine_transition_at(true, 1000000, 38, 0, &f) == ESP_OK &&
           f.stage == HC_SYSTEM_TRANSITION_FLASH);
    assert(hc_animation_engine_render_transition(&b, &f, NULL, &brightness) == ESP_OK &&
           brightness == 76);
    assert(hc_animation_engine_transition_at(true, 1400000, 38, 0, &f) == ESP_OK &&
           f.stage == HC_SYSTEM_TRANSITION_BLEND && f.progress == UINT16_MAX);
    assert(hc_animation_engine_render_transition(&b, &f, NULL, &brightness) == ESP_OK &&
           brightness == 38);
    assert(hc_animation_engine_transition_at(false, 0, 38, 38, &f) == ESP_OK);
    assert(hc_animation_engine_render_transition(&b, &f, &first, &brightness) == ESP_OK &&
           brightness == 38 && memcmp(&a, &b, sizeof(a)) == 0);
    assert(hc_animation_engine_transition_at(false, 1320000, 38, 38, &f) == ESP_OK &&
           f.stage == HC_SYSTEM_TRANSITION_CIRCLE && f.progress == UINT16_MAX);
    assert(hc_animation_engine_render_transition(&b, &f, NULL, &brightness) == ESP_OK &&
           brightness == 0);
    for (size_t i = 0; i < sizeof(b.grb); ++i) assert(b.grb[i] == 0);
    assert(hc_animation_engine_transition_at(true, 1000000, 0, 0, &f) == ESP_OK);
    assert(hc_animation_engine_render_transition(&b, &f, NULL, &brightness) == ESP_OK &&
           brightness == 0);
    for (size_t i = 0; i < sizeof(b.grb); ++i) assert(b.grb[i] == 0);
    puts("PASS: registry, White Light, Rainbow lifecycle/frozen/long uptime, ON/OFF endpoints");
    return 0;
}
