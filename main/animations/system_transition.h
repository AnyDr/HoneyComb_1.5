#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    HC_SYSTEM_TRANSITION_CIRCLE = 0,
    HC_SYSTEM_TRANSITION_FLASH,
    HC_SYSTEM_TRANSITION_BLEND,
} hc_system_transition_stage_t;

typedef struct {
    bool power_on;
    hc_system_transition_stage_t stage;
    uint16_t progress; /* Zero through UINT16_MAX, inclusive. */
    uint8_t working_brightness;
    uint8_t source_brightness;
} hc_system_transition_frame_t;

/* Render-owner-only; derives and caches radial geometry once, without allocation. */
esp_err_t hc_system_transition_init_geometry(void);

/* Render-owner-only, borrowed normalized GRB. OFF BLEND requires the caller to
 * render its frozen user source into this buffer first. No pointer is retained.
 */
esp_err_t hc_system_transition_render(uint8_t *grb, size_t pixel_count,
                                       const hc_system_transition_frame_t *frame);
/* Returns only transient output brightness; retained user settings are untouched.
 * Output is unchanged on argument error.
 */
esp_err_t hc_system_transition_brightness(const hc_system_transition_frame_t *frame,
                                           uint8_t *out_brightness);

