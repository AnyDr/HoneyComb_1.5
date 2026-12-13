#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "input_config.h"

/*
 * Confirmed circuit: GPIO21 -> 330 ohm -> passive piezo -> logic GND.
 * Button timing remains encoder-owned at 1500 ms; changing it requires an
 * explicit request. Long holds use only accepted power-transition cues.
 */


typedef enum {
    HC_BUZZER_ROTATION = 0,
    HC_BUZZER_SHORT_PRESS,
    HC_BUZZER_ACTIVE,
    HC_BUZZER_STANDBY,
    HC_BUZZER_MODE_BRIGHTNESS = 4,
    HC_BUZZER_MODE_ANIMATION = 5,
    HC_BUZZER_MODE_PARAMETER = 6,
    HC_BUZZER_DIAGNOSTIC_COMPLETE = 7,
    HC_BUZZER_LIMIT_REACHED = 8,
} hc_buzzer_event_t;

/* All calls belong to HC_Input; initialization leaves the output LOW. */
esp_err_t hc_buzzer_init(void);
/* Selects playback only; lower-priority requests are dropped, equal ones replace.
 * LIMIT_REACHED accepts at most one request per 500 ms, measured at acceptance.
 * LIMIT_REACHED cannot restart its pending or playing pattern.
 * Rejected requests are not queued or retried.
 */
bool hc_buzzer_request(hc_buzzer_event_t event);
/* Applies PWM and advances at most one note per main-loop iteration. */
void hc_buzzer_service(void);
esp_err_t hc_buzzer_stop(void);

typedef struct {
    bool active, available;
    int64_t started_us, deadline_us;
    esp_err_t last_error;
} hc_buzzer_emergency_status_t;
/* Input-task-only absolute-duration priority-3 playback. Ordinary requests and
 * stop cannot interrupt it. Repeated active requests do not restart its clock. */
bool hc_buzzer_request_emergency(int64_t now_us);
/* Input only: retained Safety acceptance timestamp identifies a genuinely new event and
 * restarts its full pattern/duration, including during older playback.
 * Duplicate or older events never extend or replay the alarm, even after stop. */
bool hc_buzzer_request_emergency_event(int64_t accepted_us);
/* Copies status only. active stays true until service physically stops PWM. */
esp_err_t hc_buzzer_get_emergency_status(int64_t now_us, hc_buzzer_emergency_status_t *out_status);
