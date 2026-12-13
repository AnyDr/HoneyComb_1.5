#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef uint16_t hc_animation_id_t;
typedef uint16_t hc_animation_parameter_id_t;

enum {
    HC_ANIMATION_NONE = 0x0000,
    HC_ANIMATION_STATIC_WHITE = 0x0001,
    HC_ANIMATION_RAINBOW_WAVE = 0x0002,
    HC_ANIMATION_DIAG_PROGRESSIVE_FILL = 0x0100,
    HC_ANIMATION_NIGHT_SKY = 0x0003,
    HC_ANIMATION_FLAME = 0x0004,
    HC_ANIMATION_RED_ALERT = 0x0005,
    HC_ANIMATION_THREE_BODIES = 0x0006,
    HC_ANIMATION_WATERFALL = 0x0007,
    HC_ANIMATION_LAVA_LAMP = 0x0008,
    HC_ANIMATION_CHAOS = 0x0009,
    HC_ANIMATION_AURORA = 0x000A,
    HC_ANIMATION_RIPPLE = 0x000B,
    HC_ANIMATION_ECLIPSE = 0x000C,
    HC_ANIMATION_HEX_PULSE = 0x000D,
    HC_ANIMATION_METEOR = 0x000E,
    HC_ANIMATION_MATRIX = 0x000F,
    HC_ANIMATION_FIRE_SIMULATION = 0x0010,
    HC_ANIMATION_SNOW_FALL = 0x0011,
    HC_ANIMATION_CONFETTI = 0x0012,
    HC_ANIMATION_HEXAGONAL_WAVES = 0x0013,
    HC_ANIMATION_GLITTER_RAINBOW = 0x0014,
};

enum {
    HC_ANIMATION_PARAMETER_NONE = 0,
    HC_ANIMATION_PARAMETER_FILL_COUNT = 1,
    HC_ANIMATION_PARAMETER_CCT_K = 2,
    HC_ANIMATION_PARAMETER_WAVE_DYNAMICS = 3,
    HC_ANIMATION_PARAMETER_NIGHT_SKY_ACTIVITY = 4,
    HC_ANIMATION_PARAMETER_FLAME_PRIMARY = 5,
    HC_ANIMATION_PARAMETER_RED_ALERT_PRIMARY = 6,
    HC_ANIMATION_PARAMETER_THREE_BODIES_PRIMARY = 7,
    HC_ANIMATION_PARAMETER_WATERFALL_PRIMARY = 8,
    HC_ANIMATION_PARAMETER_LAVA_LAMP_PRIMARY = 9,
    HC_ANIMATION_PARAMETER_CHAOS_PRIMARY = 10,
    HC_ANIMATION_PARAMETER_AURORA_PRIMARY = 11,
    HC_ANIMATION_PARAMETER_RIPPLE_PRIMARY = 12,
    HC_ANIMATION_PARAMETER_ECLIPSE_PRIMARY = 13,
    HC_ANIMATION_PARAMETER_HEX_PULSE_PRIMARY = 14,
    HC_ANIMATION_PARAMETER_METEOR_PRIMARY = 15,
    HC_ANIMATION_PARAMETER_MATRIX_PRIMARY = 16,
    HC_ANIMATION_PARAMETER_FIRE_INTENSITY = 17,
    HC_ANIMATION_PARAMETER_SNOW_DENSITY = 18,
    HC_ANIMATION_PARAMETER_PARTICLE_DENSITY = 19,
    HC_ANIMATION_PARAMETER_EXPANSION_DYNAMICS = 20,
    HC_ANIMATION_PARAMETER_GLITTER_INTENSITY = 21,
};

typedef enum {
    HC_ANIMATION_PARAMETER_CLAMP = 0,
    HC_ANIMATION_PARAMETER_WRAP = 1,
} hc_animation_parameter_behavior_t;

typedef struct {
    hc_animation_parameter_id_t id;
    const char *name;
    const char *units;
    int32_t minimum;
    int32_t maximum;
    int32_t default_value;
    int32_t step;
    hc_animation_parameter_behavior_t behavior;
} hc_animation_parameter_descriptor_t;

/*
 * Future synchronous render contract: borrowed GRB output, normalized 0..255;
 * read-only values follow descriptor order. Do not retain pointers or operate hardware.
 */
typedef esp_err_t (*hc_animation_render_fn_t)(
    uint8_t *grb,
    size_t pixel_count,
    const int32_t *parameter_values,
    size_t parameter_count,
    int64_t elapsed_us);

#define HC_ANIMATION_SNAPSHOT_MAX_BYTES 64U
#define HC_ANIMATION_REGISTRY_CAPACITY 21U

/* Render-owner lifecycle: either all callbacks are NULL with size zero, or all
 * are present with size 1..64. Capture copies the successfully prepared pose.
 * Frozen rendering is deterministic and never advances runtime or draws new
 * random values. Full-frame stateful effects instead provide activate/render,
 * no pose callbacks, size zero, and set full_frame_snapshot; Render retains
 * the normalized GRB matching DMA completion. Callbacks retain no borrowed pointers, operate no hardware,
 * allocate no per-frame resources and never modify application settings. */
typedef struct {
    hc_animation_id_t id;
    const char *name;
    const hc_animation_parameter_descriptor_t *parameters;
    size_t parameter_count;
    hc_animation_parameter_id_t primary_parameter_id;
    uint32_t frame_interval_us; /* Zero means dirty-only; this metadata schedules nothing. */
    hc_animation_render_fn_t render;
    size_t snapshot_size;
    bool full_frame_snapshot;
    esp_err_t (*activate)(int32_t primary_value, int64_t elapsed_us);
    esp_err_t (*capture)(uint8_t *out_snapshot, size_t snapshot_size);
    esp_err_t (*render_frozen)(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size);
} hc_animation_descriptor_t;

/* Validate immutable descriptors during Render PREPARE. Read-only lookup
 * does not repeat validation or invoke callbacks. Outputs unchanged on error. */
esp_err_t hc_animation_registry_validate(void);
esp_err_t hc_animation_registry_count(size_t *out_count);
/* Out-of-range indexes and unknown/unavailable/NONE IDs return ESP_ERR_NOT_FOUND. */
esp_err_t hc_animation_registry_at(size_t index,
                                 const hc_animation_descriptor_t **out_descriptor);
esp_err_t hc_animation_registry_find(hc_animation_id_t id,
                                   const hc_animation_descriptor_t **out_descriptor);
