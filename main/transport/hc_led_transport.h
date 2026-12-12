#ifndef HC_LED_TRANSPORT_H
#define HC_LED_TRANSPORT_H

#include "hc_led_encoder.h"

/* HC_Render task only. One initialization attempt per boot; no TX API in M03.C. */
esp_err_t hc_led_transport_init(void);
esp_err_t hc_led_transport_prepare(const hc_led_frame_t *frame, uint8_t brightness,
                                   size_t *out_slot);
esp_err_t hc_led_transport_discard(size_t slot);
/* Startup abort only; no transaction may own a buffer. */
esp_err_t hc_led_transport_abort(void);

#endif
