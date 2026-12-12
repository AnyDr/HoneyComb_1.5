#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hc_led_encoder.h"

static hc_led_frame_t frame, original;
static uint8_t guarded[HC_LED_DMA_BUFFER_BYTES + 2U];
static uint8_t *const buffer = guarded + 1U;

static uint8_t wire_pair(uint8_t value, unsigned pair)
{
    unsigned high = (value >> (7U - pair * 2U)) & 1U;
    unsigned low = (value >> (6U - pair * 2U)) & 1U;
    return (uint8_t)((high ? 0xC0U : 0x80U) | (low ? 0x0CU : 0x08U));
}

static void check_frame(unsigned brightness)
{
    assert(hc_led_encoder_encode(&frame, (uint8_t)brightness, buffer,
                                 HC_LED_DMA_BUFFER_BYTES) == ESP_OK);
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        const size_t offset = i * 3U;
        for (size_t channel = 0; channel < 3U; ++channel) {
            size_t source = channel;
#if HC_LED_SWAP_RG
            if (channel < 2U) source = 1U - channel;
#endif
            const uint8_t value = (uint8_t)(((unsigned)original.grb[offset + source] * brightness) / 255U);
            for (unsigned pair = 0; pair < 4U; ++pair) {
                assert(buffer[(offset + channel) * 4U + pair] == wire_pair(value, pair));
            }
        }
    }
    assert(memcmp(&frame, &original, sizeof(frame)) == 0);
    assert(guarded[0] == 0xA5U && guarded[sizeof(guarded)-1U] == 0xA5U);
    for (size_t i = HC_LED_ENCODED_DATA_BYTES; i < HC_LED_DMA_BUFFER_BYTES; ++i) {
        assert(buffer[i] == 0U);
    }
}

int main(void)
{
    memset(guarded, 0xA5, sizeof(guarded));
    assert(hc_led_encoder_init_padding(NULL, HC_LED_DMA_BUFFER_BYTES) == ESP_ERR_INVALID_ARG);
    assert(hc_led_encoder_init_padding(buffer, HC_LED_DMA_BUFFER_BYTES-1U) == ESP_ERR_INVALID_ARG);
    assert(hc_led_encoder_init_padding(buffer, HC_LED_DMA_BUFFER_BYTES+1U) == ESP_ERR_INVALID_ARG);
    for (size_t i = 0; i < sizeof(guarded); ++i) assert(guarded[i] == 0xA5U);
    assert(hc_led_encoder_init_padding(buffer, HC_LED_DMA_BUFFER_BYTES) == ESP_OK);
    for (size_t i = 0; i < HC_LED_ENCODED_DATA_BYTES; ++i) assert(buffer[i] == 0xA5U);
    assert(hc_led_frame_clear(NULL) == ESP_ERR_INVALID_ARG);
    assert(hc_led_frame_clear(&frame) == ESP_OK);
    for (size_t i = 0; i < sizeof(frame.grb); ++i) assert(frame.grb[i] == 0U);
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        uint8_t g = (uint8_t)(i * 3U), r = (uint8_t)(i * 3U + 1U), b = (uint8_t)(i * 3U + 2U);
        assert(hc_led_frame_set_pixel(&frame, i, g, r, b) == ESP_OK);
        assert(frame.grb[i*3U] == g && frame.grb[i*3U+1U] == r && frame.grb[i*3U+2U] == b);
    }
    original = frame;
    assert(hc_led_frame_set_pixel(&frame, HC_LED_PIXEL_COUNT, 1, 2, 3) == ESP_ERR_INVALID_ARG);
    assert(hc_led_frame_set_pixel(&frame, SIZE_MAX, 1, 2, 3) == ESP_ERR_INVALID_ARG);
    assert(hc_led_frame_set_pixel(NULL, 0, 1, 2, 3) == ESP_ERR_INVALID_ARG);
    assert(memcmp(&frame, &original, sizeof(frame)) == 0);
    /* Each brightness encounters all 256 possible channel values. */
    for (unsigned brightness = 0; brightness < 256U; ++brightness) check_frame(brightness);
    /* Encoder must not rewrite the tail, even to zero. */
    memset(buffer + HC_LED_ENCODED_DATA_BYTES, 0x5A, HC_LED_RESET_PADDING_BYTES);
    assert(hc_led_encoder_encode(&frame, 255, buffer, HC_LED_DMA_BUFFER_BYTES) == ESP_OK);
    for (size_t i = HC_LED_ENCODED_DATA_BYTES; i < HC_LED_DMA_BUFFER_BYTES; ++i) {
        assert(buffer[i] == 0x5AU);
    }
    assert(hc_led_encoder_init_padding(buffer, HC_LED_DMA_BUFFER_BYTES) == ESP_OK);
    uint8_t saved[sizeof(guarded)];
    memcpy(saved, guarded, sizeof(saved));
    assert(hc_led_encoder_encode(NULL, 255, buffer, HC_LED_DMA_BUFFER_BYTES) == ESP_ERR_INVALID_ARG);
    assert(hc_led_encoder_encode(&frame, 255, NULL, HC_LED_DMA_BUFFER_BYTES) == ESP_ERR_INVALID_ARG);
    assert(hc_led_encoder_encode(&frame, 255, buffer, HC_LED_DMA_BUFFER_BYTES-1U) == ESP_ERR_INVALID_ARG);
    assert(hc_led_encoder_encode(&frame, 255, buffer, HC_LED_DMA_BUFFER_BYTES+1U) == ESP_ERR_INVALID_ARG);
    assert(memcmp(saved, guarded, sizeof(saved)) == 0);
    /* Overlap is rejected in both address orders, including exact alias. */
    static union { hc_led_frame_t align; uint8_t bytes[HC_LED_DMA_BUFFER_BYTES + sizeof(frame)]; } alias;
    memset(alias.bytes, 0x5A, sizeof(alias.bytes));
    assert(hc_led_encoder_encode((hc_led_frame_t *)alias.bytes, 255, alias.bytes, HC_LED_DMA_BUFFER_BYTES) == ESP_ERR_INVALID_ARG);
    assert(hc_led_encoder_encode((hc_led_frame_t *)alias.bytes, 255, alias.bytes+1U, HC_LED_DMA_BUFFER_BYTES) == ESP_ERR_INVALID_ARG);
    assert(hc_led_encoder_encode((hc_led_frame_t *)(alias.bytes+1U), 255, alias.bytes, HC_LED_DMA_BUFFER_BYTES) == ESP_ERR_INVALID_ARG);
    for (size_t i = 0; i < sizeof(alias.bytes); ++i) assert(alias.bytes[i] == 0x5AU);
    assert(memcmp(&frame, &original, sizeof(frame)) == 0);
    printf("PASS swap=%d: 256 full frames, 65536 channel/brightness combinations, 2727936 encoded data bytes, guard/tail/overlap checks\n", HC_LED_SWAP_RG);
    return 0;
}
