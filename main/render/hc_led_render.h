#ifndef HC_LED_RENDER_H
#define HC_LED_RENDER_H

#include <stdbool.h>
#include "esp_err.h"

/* HC_Render PREPARE only; black frames are encoded in RAM, never submitted. */
esp_err_t hc_led_render_prepare(void);
void hc_led_render_abort(void);
/* Service ownership only; no frame scheduling or TX grant in M03.D.1. */
bool hc_led_render_service(void);

#endif
