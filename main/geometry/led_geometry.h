#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* Source-reference coordinates in tenths of a millimetre; no frame transform is applied. */
#define HC_LED_GEOMETRY_UNITS_PER_MM 10U

typedef struct {
    uint16_t x10;
    uint16_t y10;
} hc_led_geometry_point_t;

/* Electrical LED address lookup; copies one point and never exposes table storage.
 * NULL output or an invalid address returns ESP_ERR_INVALID_ARG, leaving output unchanged.
 */
esp_err_t hc_led_geometry_get_position(size_t address,
                                      hc_led_geometry_point_t *out_position);
