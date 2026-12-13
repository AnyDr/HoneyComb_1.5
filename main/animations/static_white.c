#include "static_white.h"
#include "board_config.h"

static const hc_animation_parameter_descriptor_t s_parameters[] = {
    {
        .id = HC_ANIMATION_PARAMETER_CCT_K,
        .name = "Color Temperature",
        .units = "K",
        .minimum = 2700,
        .maximum = 6500,
        .default_value = 4000,
        .step = 100,
        .behavior = HC_ANIMATION_PARAMETER_CLAMP,
    }
};

typedef struct {
    int32_t kelvin;
    uint8_t red;
    uint8_t green;
    uint8_t blue;
} cct_anchor_t;

/* Experimental RGB anchors for operator calibration, not measured CCT. */
static const cct_anchor_t s_cct_anchors[] = {
    {2700, 255, 207, 24},
    {3500, 255, 214, 90},
    {4600, 255, 229, 168},
    {5500, 255, 243, 223},
    {6500, 255, 255, 255},
};

static uint8_t interpolate_channel(uint8_t low, uint8_t high,
                                  uint32_t offset, uint32_t span)
{
    return (uint8_t)(((uint32_t)low * (span - offset) + (uint32_t)high * offset +
                      span / 2U) / span);
}

static esp_err_t render_static_white(uint8_t *grb, size_t pixel_count,
                                     const int32_t *parameter_values,
                                     size_t parameter_count, int64_t elapsed_us)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !parameter_values ||
        parameter_count != 1 || elapsed_us < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    int32_t kelvin = parameter_values[0];
    if (kelvin < 2700 || kelvin > 6500 || (kelvin - 2700) % 100 != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t upper = 1;
    while (upper + 1U < sizeof(s_cct_anchors) / sizeof(s_cct_anchors[0]) &&
           kelvin > s_cct_anchors[upper].kelvin) {
        upper++;
    }
    const cct_anchor_t *low = &s_cct_anchors[upper - 1U];
    const cct_anchor_t *high = &s_cct_anchors[upper];
    uint32_t offset_k = (uint32_t)(kelvin - low->kelvin);
    uint32_t span = (uint32_t)(high->kelvin - low->kelvin);
    uint8_t red = interpolate_channel(low->red, high->red, offset_k, span);
    uint8_t green = interpolate_channel(low->green, high->green, offset_k, span);
    uint8_t blue = interpolate_channel(low->blue, high->blue, offset_k, span);
    for (size_t i = 0; i < pixel_count; i++) {
        size_t offset = i * HC_LED_COLOR_BYTES_PER_PIXEL;
        grb[offset] = green;
        grb[offset + 1] = red;
        grb[offset + 2] = blue;
    }
    return ESP_OK;
}

const hc_animation_descriptor_t hc_animation_static_white = {
    .id = HC_ANIMATION_STATIC_WHITE,
    .name = "White Light",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters) / sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_CCT_K,
    .frame_interval_us = 0,
    .render = render_static_white,
};
