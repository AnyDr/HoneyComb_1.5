#ifndef HC_LED_FRAME_H
#define HC_LED_FRAME_H

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "board_config.h"

/* Caller-owned normalized GRB; HC_Render owns the instance when integrated. */
typedef struct {
    uint8_t grb[HC_LED_PIXEL_COUNT * HC_LED_COLOR_BYTES_PER_PIXEL];
} hc_led_frame_t;

_Static_assert(sizeof(hc_led_frame_t) == 2664U, "Unexpected GRB frame size");

esp_err_t hc_led_frame_clear(hc_led_frame_t *frame);
esp_err_t hc_led_frame_set_pixel(hc_led_frame_t *frame, size_t address,
                                 uint8_t green, uint8_t red, uint8_t blue);

#endif
