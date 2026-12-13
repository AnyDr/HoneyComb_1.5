#pragma once

#include "animation_registry.h"
#include "system_transition.h"
#include "hc_led_frame.h"

/* Render-owned, copied pose; no pointers to live effect state or pixels.
 * A caller may retain separate prepared/in-flight/confirmed copies. Only
 * matching successful TX may promote a pose to confirmed presentation. */
typedef struct {
    hc_animation_id_t animation_id;
    hc_animation_parameter_id_t parameter_id;
    int32_t parameter_value;
    int64_t elapsed_us;
    uint8_t brightness;
    bool full_frame_snapshot; /* Render owns pixels separately; never a live pointer. */
    uint8_t effect_pose[HC_ANIMATION_SNAPSHOT_MAX_BYTES];
    size_t effect_pose_size;
} hc_animation_frame_snapshot_t;

/* All engine operations belong to Render. No hardware, queue or allocation. */
esp_err_t hc_animation_engine_init(void);
esp_err_t hc_animation_engine_activate(hc_animation_id_t id, int32_t primary_value);
/* Explicit activation starts elapsed time at zero; brightness changes and
 * parameter retargeting do not activate again. Pose is committed on success. */
esp_err_t hc_animation_engine_render(hc_led_frame_t *frame, int32_t primary_value,
    int64_t elapsed_us, uint8_t brightness, hc_animation_frame_snapshot_t *pose);
esp_err_t hc_animation_engine_render_frozen(hc_led_frame_t *frame,
    const hc_animation_frame_snapshot_t *pose);
esp_err_t hc_animation_engine_render_transition(hc_led_frame_t *frame,
    const hc_system_transition_frame_t *transition,
    const hc_animation_frame_snapshot_t *source, uint8_t *brightness);
/* For a stateful source, pixels must be the separately retained matching
 * confirmed normalized frame. NULL is valid for compact poses only. */
esp_err_t hc_animation_engine_render_transition_with_frame(hc_led_frame_t *frame,
    const hc_system_transition_frame_t *transition,
    const hc_animation_frame_snapshot_t *source, const hc_led_frame_t *source_frame,
    uint8_t *brightness);
/* Time-to-stage mapping clamps at the last endpoint; caller still owns
 * mandatory TX, deadlines and transition completion. */
esp_err_t hc_animation_engine_transition_at(bool power_on, int64_t elapsed_us,
    uint8_t working_brightness, uint8_t source_brightness,
    hc_system_transition_frame_t *out);
