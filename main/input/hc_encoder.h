#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#include "input_config.h"

typedef struct {
    int64_t time_us;
    uint8_t previous_ab;
    uint8_t ab;
    int8_t transition;
    int8_t steps;
    bool invalid;
} hc_encoder_rotation_event_t;

typedef enum {
    HC_ENCODER_BUTTON_PRESS   = 1U << 0,
    HC_ENCODER_BUTTON_RELEASE = 1U << 1,
    HC_ENCODER_POWER_TOGGLE   = 1U << 2,
    HC_ENCODER_SINGLE_CLICK   = 1U << 3,
    HC_ENCODER_DOUBLE_CLICK   = 1U << 4,
} hc_encoder_button_event_t;

esp_err_t hc_encoder_init(void);
bool hc_encoder_read_rotation(hc_encoder_rotation_event_t *event);
uint8_t hc_encoder_poll_button(void);
int64_t hc_encoder_gesture_start_us(void);
void hc_encoder_rearm_after_trip(void);
/* Input-task-only; suppresses pending clicks and the current pressed gesture. */
void hc_encoder_cancel_clicks(void);
uint32_t hc_encoder_take_dropped_events(void);
