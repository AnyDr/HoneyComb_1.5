#pragma once

#include <stddef.h>
#include <stdint.h>
#include "animation_registry.h"

#ifndef HC_RAINBOW_SMOOTHING_US
#define HC_RAINBOW_SMOOTHING_US 300000LL
#endif
#define HC_RAINBOW_FRAME_INTERVAL_US 33333U

/* Fractional cycles modulo one; wavelength and velocity use Q16.16 lamp
 * lengths and lamp lengths/second. This copied pose owns no borrowed memory. */
typedef struct {
    uint32_t phase_cycles_q32;
    uint32_t wavelength_q16;
    uint32_t velocity_q16;
} hc_rainbow_wave_snapshot_t;

extern const hc_animation_descriptor_t hc_animation_rainbow_wave;

/* Render-owner-only. Explicit activation restarts phase; ordinary updates do not.
 * Advance requires nondecreasing elapsed time relative to that activation.
 * Errors leave runtime and query outputs unchanged. */
esp_err_t hc_rainbow_wave_activate(int32_t dynamics, int64_t elapsed_us);
esp_err_t hc_rainbow_wave_advance(int32_t dynamics, int64_t elapsed_us);
esp_err_t hc_rainbow_wave_get_snapshot(hc_rainbow_wave_snapshot_t *out_snapshot);
esp_err_t hc_rainbow_wave_get_mapping(int32_t position, uint32_t *out_wavelength_q16,
                                      uint32_t *out_velocity_q16);

/* Pure normalized GRB reconstruction; does not advance or rewind live motion. */
esp_err_t hc_rainbow_wave_render_snapshot(uint8_t *grb, size_t pixel_count,
                                          const hc_rainbow_wave_snapshot_t *snapshot);
