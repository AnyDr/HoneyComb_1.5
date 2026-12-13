#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "animation_engine.h"
#include "animation_config.h"
#include "diagnostic_config.h"
#if HC_ENABLE_FIRE_SIMULATION
#include "fire_simulation.h"
#include "hc_frozen_frames.h"
#endif

static hc_led_frame_t a, b;
static hc_animation_frame_snapshot_t first, latest;

static const hc_animation_id_t expected_ids[] = {
    HC_ANIMATION_STATIC_WHITE,
#if HC_ENABLE_DIAG_PROGRESSIVE_FILL
    HC_ANIMATION_DIAG_PROGRESSIVE_FILL,
#endif
    HC_ANIMATION_RAINBOW_WAVE,
#if HC_ENABLE_NIGHT_SKY
    HC_ANIMATION_NIGHT_SKY,
#endif
#if HC_ENABLE_FLAME
    HC_ANIMATION_FLAME,
#endif
#if HC_ENABLE_RED_ALERT
    HC_ANIMATION_RED_ALERT,
#endif
#if HC_ENABLE_THREE_BODIES
    HC_ANIMATION_THREE_BODIES,
#endif
#if HC_ENABLE_WATERFALL
    HC_ANIMATION_WATERFALL,
#endif
#if HC_ENABLE_LAVA_LAMP
    HC_ANIMATION_LAVA_LAMP,
#endif
#if HC_ENABLE_CHAOS
    HC_ANIMATION_CHAOS,
#endif
#if HC_ENABLE_AURORA
    HC_ANIMATION_AURORA,
#endif
#if HC_ENABLE_RIPPLE
    HC_ANIMATION_RIPPLE,
#endif
#if HC_ENABLE_ECLIPSE
    HC_ANIMATION_ECLIPSE,
#endif
#if HC_ENABLE_HEX_PULSE
    HC_ANIMATION_HEX_PULSE,
#endif
#if HC_ENABLE_METEOR
    HC_ANIMATION_METEOR,
#endif
#if HC_ENABLE_MATRIX
    HC_ANIMATION_MATRIX,
#endif
#if HC_ENABLE_FIRE_SIMULATION
    HC_ANIMATION_FIRE_SIMULATION,
#endif
#if HC_ENABLE_SNOW_FALL
    HC_ANIMATION_SNOW_FALL,
#endif
#if HC_ENABLE_CONFETTI
    HC_ANIMATION_CONFETTI,
#endif
#if HC_ENABLE_HEXAGONAL_WAVES
    HC_ANIMATION_HEXAGONAL_WAVES,
#endif
#if HC_ENABLE_GLITTER_RAINBOW
    HC_ANIMATION_GLITTER_RAINBOW,
#endif
};

#if HC_ENABLE_FIRE_SIMULATION
static hc_frozen_frames_t bank;

/* Exercise the same role helper used by production Render, including
 * overwrite/discard, uncertain in-flight return and confirmed ID binding. */
static void check_frozen_bank(void)
{
    hc_frozen_frames_init(&bank);
    memset(&a,0x12,sizeof(a)); memset(&b,0x34,sizeof(b));
    assert(!hc_frozen_frames_get(&bank,1));
    hc_frozen_frames_stage(&bank,&a,1);
    assert(hc_frozen_frames_ready_matches(&bank,1));
    hc_frozen_frames_submit(&bank);
    hc_frozen_frames_stage(&bank,&b,2); /* preparing while 1 is in flight */
    assert(!hc_frozen_frames_confirm(&bank,2));
    assert(hc_frozen_frames_confirm(&bank,1));
    assert(memcmp(hc_frozen_frames_get(&bank,1),&a,sizeof(a))==0);
    memset(&b,0x56,sizeof(b));
    hc_frozen_frames_stage(&bank,&b,3); /* discard ready 2 */
    assert(!hc_frozen_frames_ready_matches(&bank,2));
    hc_frozen_frames_submit(&bank);
    assert(memcmp(hc_frozen_frames_get(&bank,1),&a,sizeof(a))==0);
    /* 3 failed/was interrupted: no confirm; stage and submit 4 instead. */
    memset(&a,0x78,sizeof(a));
    hc_frozen_frames_stage(&bank,&a,4);
    hc_frozen_frames_submit(&bank);
    assert(!hc_frozen_frames_confirm(&bank,3));
    assert(hc_frozen_frames_confirm(&bank,4));
    assert(!hc_frozen_frames_get(&bank,1));
    assert(memcmp(hc_frozen_frames_get(&bank,4),&a,sizeof(a))==0);
    assert(bank.ready!=bank.inflight && bank.ready!=bank.confirmed && bank.inflight!=bank.confirmed);
}

static void check_fire(void)
{
    hc_fire_simulation_stats_t before, after;
    hc_fire_simulation_get_stats(&before);
    assert(hc_animation_engine_activate(HC_ANIMATION_FIRE_SIMULATION,17)==ESP_OK);
    for (int64_t t=0;t<=800000;t+=20000)
        assert(hc_animation_engine_render(&a,t<400000?17:34,t,38,&first)==ESP_OK);
    hc_fire_simulation_get_stats(&after);
    assert(after.steps-before.steps==20 && after.dropped_steps==before.dropped_steps);
    assert(first.full_frame_snapshot && first.effect_pose_size==0U);
#if !HC_FIRE_SINGLE_LAYER_ENABLED
    bool visible=false;
    for (size_t i=0;i<sizeof(a.grb);++i) if (a.grb[i]) visible=true;
    assert(visible);
#endif
    assert(hc_animation_engine_render_frozen(&b,&first)==ESP_ERR_INVALID_STATE);
    /* No catch-up limit exceeded in either run, same parameter event time. */
    assert(hc_animation_engine_activate(HC_ANIMATION_FIRE_SIMULATION,17)==ESP_OK);
    for (int64_t t=0;t<=800000;t+=80000)
        assert(hc_animation_engine_render(&b,t<400000?17:34,t,38,&latest)==ESP_OK);
    assert(memcmp(&a,&b,sizeof(a))==0);
    hc_fire_simulation_get_stats(&before);
    assert(hc_animation_engine_render(&b,0,2000000,38,&latest)==ESP_OK);
    hc_fire_simulation_get_stats(&after);
    assert(after.steps-before.steps==3 && after.dropped_steps-before.dropped_steps==27 &&
           after.catchup_limit_hits-before.catchup_limit_hits==1);
    assert(hc_animation_engine_render(&b,0,1999999,38,&latest)==ESP_ERR_INVALID_ARG);
    assert(hc_animation_engine_render(&b,0,INT64_MAX,38,&latest)==ESP_OK);

    assert(hc_animation_engine_activate(HC_ANIMATION_STATIC_WHITE,4000)==ESP_OK);
    assert(hc_animation_engine_render(&b,4000,0,38,&latest)==ESP_OK);
    hc_system_transition_frame_t off;
    uint8_t brightness;
    assert(hc_animation_engine_transition_at(false,0,38,38,&off)==ESP_OK);
    assert(hc_animation_engine_render_transition(&b,&off,&first,&brightness)==ESP_ERR_INVALID_ARG);
    assert(hc_animation_engine_render_transition_with_frame(&b,&off,&first,&a,&brightness)==ESP_OK);
    assert(brightness==38 && memcmp(&a,&b,sizeof(a))==0);
    first.full_frame_snapshot=false;
    assert(hc_animation_engine_render_transition_with_frame(&b,&off,&first,&a,&brightness)==ESP_ERR_INVALID_ARG);
    check_frozen_bank();
    puts("PASS: Fire fixed-step cadence, bounded catch-up, full-frame OFF, role ownership");
}
#endif

/* Test the actual registered callbacks through the production Engine.
 * No comparison of padding bytes in poses; compare normalized GRB instead.
 * Fixed retarget event times are identical in the dense and sparse runs.
 * Visual smoothness, gamma and actual target pacing require separate evidence. */
static void check_collection(void)
{
    size_t count = 0;
    assert(hc_animation_registry_count(&count) == ESP_OK &&
           count == sizeof(expected_ids) / sizeof(expected_ids[0]));
    for (size_t i = 0; i < count; ++i) {
        const hc_animation_descriptor_t *d, *found;
        assert(hc_animation_registry_at(i, &d) == ESP_OK && d->id == expected_ids[i]);
        assert(hc_animation_registry_find(d->id, &found) == ESP_OK && d == found);
        const hc_animation_parameter_descriptor_t *p = d->parameters;
        assert(d->parameter_count == 1U && p->id == d->primary_parameter_id);
        assert(d->snapshot_size <= HC_ANIMATION_SNAPSHOT_MAX_BYTES);
#if HC_ENABLE_FIRE_SIMULATION
        if (d->full_frame_snapshot) {
            assert(d->id==HC_ANIMATION_FIRE_SIMULATION);
            check_fire();
            continue;
        }
#endif
        const int32_t def = p->default_value;
        assert(hc_animation_engine_activate(d->id, def) == ESP_OK);
        memset(&a, 0x55, sizeof(a));
        assert(hc_animation_engine_render(&a, def, 100000, 38, &first) == ESP_OK);
        assert(first.animation_id == d->id && first.effect_pose_size == d->snapshot_size);
        memset(&b, 0xaa, sizeof(b));
        assert(hc_animation_engine_render_frozen(&b, &first) == ESP_OK);
        assert(memcmp(&a, &b, sizeof(a)) == 0);
        assert(hc_animation_engine_render(&b, p->maximum, 150000, 90, &latest) == ESP_OK);
        assert(hc_animation_engine_render(&b, p->minimum, 250000, 20, &latest) == ESP_OK);
        assert(hc_animation_engine_render(&b, p->minimum, 1000000, 20, &latest) == ESP_OK);
        assert(hc_animation_engine_render(&b, p->minimum, 999999, 20, &latest) == ESP_ERR_INVALID_ARG);
        assert(hc_animation_engine_render_frozen(&b, &first) == ESP_OK &&
               memcmp(&a, &b, sizeof(a)) == 0);
        /* Repeated activation and a different sentinel expose unwritten pixels. */
        assert(hc_animation_engine_activate(d->id, def) == ESP_OK);
        memset(&b, 0x33, sizeof(b));
        assert(hc_animation_engine_render(&b, def, 100000, 38, &latest) == ESP_OK &&
               memcmp(&a, &b, sizeof(a)) == 0);
        assert(hc_animation_engine_render(&b, p->maximum + 1, 150000, 38, &latest) == ESP_ERR_INVALID_ARG);
        assert(hc_animation_engine_render(&b, p->minimum - 1, 150000, 38, &latest) == ESP_ERR_INVALID_ARG);

        /* Same fixed retarget times, with and without intermediate frames.
         * Use one short window so deterministic event-crossing rounding does
         * not masquerade as a scheduler or visual regression. */
        assert(hc_animation_engine_activate(d->id, def) == ESP_OK);
        assert(hc_animation_engine_render(&a, p->maximum, 100000, 38, &first) == ESP_OK);
        assert(hc_animation_engine_render(&a, p->maximum, 900000, 38, &first) == ESP_OK);
        assert(hc_animation_engine_activate(d->id, def) == ESP_OK);
        assert(hc_animation_engine_render(&b, p->maximum, 100000, 38, &latest) == ESP_OK);
        for (int64_t t = 150000; t < 900000; t += 50000)
            assert(hc_animation_engine_render(&b, p->maximum, t, 38, &latest) == ESP_OK);
        assert(hc_animation_engine_render(&b, p->maximum, 900000, 38, &latest) == ESP_OK);
        assert(memcmp(&a, &b, sizeof(a)) == 0);
        assert(hc_animation_engine_render(&b, def, INT64_C(5000000000), 38, &latest) == ESP_OK);
        /* Frozen pose from a previous activation must survive a different effect. */
        assert(hc_animation_engine_activate(HC_ANIMATION_STATIC_WHITE, 4000) == ESP_OK);
        assert(hc_animation_engine_render(&b, 4000, 0, 38, &latest) == ESP_OK);
        assert(hc_animation_engine_render_frozen(&b, &first) == ESP_OK &&
               memcmp(&a, &b, sizeof(a)) == 0);
        hc_system_transition_frame_t off;
        uint8_t brightness;
        assert(hc_animation_engine_transition_at(false, 0, 38, 38, &off) == ESP_OK);
        assert(hc_animation_engine_render_transition(&b, &off, &first, &brightness) == ESP_OK &&
               brightness == 38 && memcmp(&a, &b, sizeof(a)) == 0);
    }
    const hc_animation_descriptor_t *d;
    assert(hc_animation_registry_at(count, &d) == ESP_ERR_NOT_FOUND);
#if !HC_ENABLE_NIGHT_SKY
    assert(hc_animation_registry_find(HC_ANIMATION_NIGHT_SKY, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_FLAME
    assert(hc_animation_registry_find(HC_ANIMATION_FLAME, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_RED_ALERT
    assert(hc_animation_registry_find(HC_ANIMATION_RED_ALERT, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_THREE_BODIES
    assert(hc_animation_registry_find(HC_ANIMATION_THREE_BODIES, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_WATERFALL
    assert(hc_animation_registry_find(HC_ANIMATION_WATERFALL, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_LAVA_LAMP
    assert(hc_animation_registry_find(HC_ANIMATION_LAVA_LAMP, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_CHAOS
    assert(hc_animation_registry_find(HC_ANIMATION_CHAOS, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_AURORA
    assert(hc_animation_registry_find(HC_ANIMATION_AURORA, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_RIPPLE
    assert(hc_animation_registry_find(HC_ANIMATION_RIPPLE, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_ECLIPSE
    assert(hc_animation_registry_find(HC_ANIMATION_ECLIPSE, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_HEX_PULSE
    assert(hc_animation_registry_find(HC_ANIMATION_HEX_PULSE, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_METEOR
    assert(hc_animation_registry_find(HC_ANIMATION_METEOR, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_MATRIX
    assert(hc_animation_registry_find(HC_ANIMATION_MATRIX, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_DIAG_PROGRESSIVE_FILL
    assert(hc_animation_registry_find(HC_ANIMATION_DIAG_PROGRESSIVE_FILL, &d) == ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_FIRE_SIMULATION
    assert(hc_animation_registry_find(HC_ANIMATION_FIRE_SIMULATION,&d)==ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_SNOW_FALL
    assert(hc_animation_registry_find(HC_ANIMATION_SNOW_FALL,&d)==ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_CONFETTI
    assert(hc_animation_registry_find(HC_ANIMATION_CONFETTI,&d)==ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_HEXAGONAL_WAVES
    assert(hc_animation_registry_find(HC_ANIMATION_HEXAGONAL_WAVES,&d)==ESP_ERR_NOT_FOUND);
#endif
#if !HC_ENABLE_GLITTER_RAINBOW
    assert(hc_animation_registry_find(HC_ANIMATION_GLITTER_RAINBOW,&d)==ESP_ERR_NOT_FOUND);
#endif
    printf("PASS: %zu registered effects: lifecycle, full GRB, bounds, skipped frames, frozen/OFF, long uptime\n", count);
}

int main(void)
{
    assert(hc_animation_engine_init() == ESP_OK);
    size_t count = 0;
    assert(hc_animation_registry_count(&count) == ESP_OK && count == sizeof(expected_ids) / sizeof(expected_ids[0]));
    const hc_animation_descriptor_t *d;
    assert(hc_animation_registry_at(0, &d) == ESP_OK &&
           d->id == HC_ANIMATION_STATIC_WHITE && d->frame_interval_us == 0);
    check_collection();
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
