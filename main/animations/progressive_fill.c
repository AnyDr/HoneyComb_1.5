#include "animation_config.h"
#include "progressive_fill.h"

#if HC_ENABLE_DIAG_PROGRESSIVE_FILL
#include <string.h>
#include "board_config.h"

static const hc_animation_parameter_descriptor_t s_parameters[] = {
    {
        .id = HC_ANIMATION_PARAMETER_FILL_COUNT,
        .name = "Filled LEDs",
        .units = "LEDs",
        .minimum = 0,
        .maximum = HC_LED_PIXEL_COUNT,
        .default_value = 0,
        .step = 1,
        .behavior = HC_ANIMATION_PARAMETER_WRAP,
    }
};

static esp_err_t render_diag_progressive_fill(uint8_t *grb, size_t pixel_count,
                                             const int32_t *parameter_values,
                                             size_t parameter_count, int64_t elapsed_us)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !parameter_values ||
        parameter_count != 1 || elapsed_us < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    int32_t count = parameter_values[0];
    if (count < 0 || count > (int32_t)HC_LED_PIXEL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(grb, 0, ((size_t)HC_LED_PIXEL_COUNT * HC_LED_COLOR_BYTES_PER_PIXEL));
    memset(grb, UINT8_MAX, (size_t)count * HC_LED_COLOR_BYTES_PER_PIXEL);
    return ESP_OK;
}

const hc_animation_descriptor_t hc_animation_diag_progressive_fill = {
    .id = HC_ANIMATION_DIAG_PROGRESSIVE_FILL,
    .name = "LED Diagnostics",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters) / sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_FILL_COUNT,
    .frame_interval_us = 0,
    .render = render_diag_progressive_fill,
};
#endif
