#include "hc_led_encoder.h"
#include <stdbool.h>
#include <string.h>

/* Each pair of source bits maps to one wire byte, MSB first. The table is
 * byte-addressed, independent of CPU endian and destination alignment.
 */
#define HC_SYMBOL(v, bit) (((v) & (1U << (bit))) ? HC_LED_SPI_SYMBOL_ONE : HC_LED_SPI_SYMBOL_ZERO)
#define HC_PAIR(v, bit) ((HC_SYMBOL(v, (bit) + 1U) << 4U) | HC_SYMBOL(v, bit))
#define HC_ENTRY(v) {HC_PAIR(v, 6U), HC_PAIR(v, 4U), HC_PAIR(v, 2U), HC_PAIR(v, 0U)}
#define HC_ROW(n) HC_ENTRY((n)+0U), HC_ENTRY((n)+1U), HC_ENTRY((n)+2U), HC_ENTRY((n)+3U), \
                  HC_ENTRY((n)+4U), HC_ENTRY((n)+5U), HC_ENTRY((n)+6U), HC_ENTRY((n)+7U), \
                  HC_ENTRY((n)+8U), HC_ENTRY((n)+9U), HC_ENTRY((n)+10U), HC_ENTRY((n)+11U), \
                  HC_ENTRY((n)+12U), HC_ENTRY((n)+13U), HC_ENTRY((n)+14U), HC_ENTRY((n)+15U)
static const uint8_t s_lut[256][4] = {
    HC_ROW(0U), HC_ROW(16U), HC_ROW(32U), HC_ROW(48U),
    HC_ROW(64U), HC_ROW(80U), HC_ROW(96U), HC_ROW(112U),
    HC_ROW(128U), HC_ROW(144U), HC_ROW(160U), HC_ROW(176U),
    HC_ROW(192U), HC_ROW(208U), HC_ROW(224U), HC_ROW(240U),
};
#undef HC_ROW
#undef HC_ENTRY
#undef HC_PAIR
#undef HC_SYMBOL

_Static_assert(sizeof(s_lut) == 1024U, "Unexpected encoder LUT size");
_Static_assert(sizeof(hc_led_frame_t) == HC_LED_FRAMEBUFFER_BYTES, "Frame size mismatch");
_Static_assert(HC_LED_ENCODED_DATA_BYTES == sizeof(hc_led_frame_t) * 4U,
               "Encoded frame size mismatch");

static bool ranges_overlap(const void *source, size_t source_size,
                           const void *destination, size_t destination_size)
{
    /* Integer address differences avoid relational comparison of unrelated
     * C objects and avoid overflow when calculating interval end addresses.
     */
    const uintptr_t a = (uintptr_t)source;
    const uintptr_t b = (uintptr_t)destination;
    return a <= b ? b - a < source_size : a - b < destination_size;
}

esp_err_t hc_led_encoder_init_padding(uint8_t *buffer, size_t size)
{
    if (!buffer || size != HC_LED_DMA_BUFFER_BYTES) return ESP_ERR_INVALID_ARG;
    memset(buffer + HC_LED_ENCODED_DATA_BYTES, 0, HC_LED_RESET_PADDING_BYTES);
    return ESP_OK;
}

static inline void encode_channel(uint8_t value, uint8_t brightness, uint8_t *out)
{
    const uint8_t scaled = (uint8_t)(((uint32_t)value * brightness) / 255U);
    memcpy(out, s_lut[scaled], sizeof(s_lut[0]));
}

esp_err_t hc_led_encoder_encode(const hc_led_frame_t *frame, uint8_t brightness,
                                uint8_t *buffer, size_t size)
{
    if (!frame || !buffer || size != HC_LED_DMA_BUFFER_BYTES ||
        ranges_overlap(frame, sizeof(*frame), buffer, size)) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t pixel = 0; pixel < HC_LED_PIXEL_COUNT; ++pixel) {
        const uint8_t *grb = frame->grb + pixel * HC_LED_COLOR_BYTES_PER_PIXEL;
        uint8_t *out = buffer + pixel * HC_LED_COLOR_BYTES_PER_PIXEL * sizeof(s_lut[0]);
#if HC_LED_SWAP_RG
        encode_channel(grb[1], brightness, out);
        encode_channel(grb[0], brightness, out + 4U);
#else
        encode_channel(grb[0], brightness, out);
        encode_channel(grb[1], brightness, out + 4U);
#endif
        encode_channel(grb[2], brightness, out + 8U);
    }
    return ESP_OK;
}
