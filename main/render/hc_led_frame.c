#include "hc_led_frame.h"
#include <string.h>

esp_err_t hc_led_frame_clear(hc_led_frame_t *frame)
{
    if (!frame) return ESP_ERR_INVALID_ARG;
    memset(frame->grb, 0, sizeof(frame->grb));
    return ESP_OK;
}

esp_err_t hc_led_frame_set_pixel(hc_led_frame_t *frame, size_t address,
                                 uint8_t green, uint8_t red, uint8_t blue)
{
    if (!frame || address >= HC_LED_PIXEL_COUNT) return ESP_ERR_INVALID_ARG;
    const size_t offset = address * HC_LED_COLOR_BYTES_PER_PIXEL;
    frame->grb[offset] = green;
    frame->grb[offset + 1U] = red;
    frame->grb[offset + 2U] = blue;
    return ESP_OK;
}
