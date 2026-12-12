#ifndef HC_LED_ENCODER_H
#define HC_LED_ENCODER_H

#include "hc_led_frame.h"
#include "led_transport_config.h"

/* Caller owns an exclusive, writable full-size buffer. Initialize its reset
 * tail once before use. Neither function allocates memory or starts TX.
 * Invalid arguments leave the destination unchanged. DMA ownership and
 * alignment are enforced by the transport, not this byte-oriented encoder.
 */
esp_err_t hc_led_encoder_init_padding(uint8_t *buffer, size_t size);

/* Writes only the encoded data prefix; preserves the reset tail and input.
 * Source and destination must not overlap. Brightness is applied exactly once.
 */
esp_err_t hc_led_encoder_encode(const hc_led_frame_t *frame, uint8_t brightness,
                                uint8_t *buffer, size_t size);

#endif
