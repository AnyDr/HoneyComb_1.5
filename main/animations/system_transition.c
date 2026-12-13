#include <string.h>
#include "system_transition.h"
#include "system_transition_config.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

_Static_assert(HC_SYSTEM_ON_CIRCLE_US > 0 && HC_SYSTEM_ON_FLASH_US > 0 &&
               HC_SYSTEM_ON_BLEND_US > 0 && HC_SYSTEM_ON_FRAME_INTERVAL_US > 0 &&
               HC_SYSTEM_OFF_CIRCLE_US > 0 && HC_SYSTEM_OFF_FLASH_US > 0 &&
               HC_SYSTEM_OFF_BLEND_US > 0 && HC_SYSTEM_OFF_FRAME_INTERVAL_US > 0,
               "System transition durations and intervals must be positive");
_Static_assert(HC_SYSTEM_ON_RED >= 0 && HC_SYSTEM_ON_RED <= UINT8_MAX &&
               HC_SYSTEM_ON_GREEN >= 0 && HC_SYSTEM_ON_GREEN <= UINT8_MAX &&
               HC_SYSTEM_ON_BLUE >= 0 && HC_SYSTEM_ON_BLUE <= UINT8_MAX &&
               HC_SYSTEM_OFF_RED >= 0 && HC_SYSTEM_OFF_RED <= UINT8_MAX &&
               HC_SYSTEM_OFF_GREEN >= 0 && HC_SYSTEM_OFF_GREEN <= UINT8_MAX &&
               HC_SYSTEM_OFF_BLUE >= 0 && HC_SYSTEM_OFF_BLUE <= UINT8_MAX,
               "System transition RGB must be 0..255");
_Static_assert(HC_SYSTEM_ON_EDGE_WIDTH_X10 > 0 &&
               HC_SYSTEM_ON_EDGE_WIDTH_X10 <= UINT16_MAX &&
               HC_SYSTEM_OFF_EDGE_WIDTH_X10 > 0 &&
               HC_SYSTEM_OFF_EDGE_WIDTH_X10 <= UINT16_MAX,
               "System transition edge widths must be 1..UINT16_MAX");
_Static_assert(HC_SYSTEM_ON_CIRCLE_START_PERCENT >= 0 &&
               HC_SYSTEM_ON_CIRCLE_START_PERCENT <= 100 &&
               HC_SYSTEM_ON_CIRCLE_END_PERCENT >= 0 &&
               HC_SYSTEM_ON_CIRCLE_END_PERCENT <= 100 &&
               HC_SYSTEM_OFF_CIRCLE_START_PERCENT >= 0 &&
               HC_SYSTEM_OFF_CIRCLE_START_PERCENT <= 100 &&
               HC_SYSTEM_OFF_CIRCLE_END_PERCENT >= 0 &&
               HC_SYSTEM_OFF_CIRCLE_END_PERCENT <= 100,
               "System transition circle percentages must be 0..100");
_Static_assert((HC_SYSTEM_ON_BRIGHTNESS_SMOOTH == 0 ||
                HC_SYSTEM_ON_BRIGHTNESS_SMOOTH == 1) &&
               (HC_SYSTEM_OFF_BRIGHTNESS_SMOOTH == 0 ||
                HC_SYSTEM_OFF_BRIGHTNESS_SMOOTH == 1),
               "System transition brightness smoothing must be 0 or 1");
_Static_assert(HC_SYSTEM_ON_FLASH_NUMERATOR > 0 &&
               HC_SYSTEM_ON_FLASH_NUMERATOR <= UINT16_MAX &&
               HC_SYSTEM_ON_FLASH_DENOMINATOR > 0 &&
               HC_SYSTEM_ON_FLASH_DENOMINATOR <= UINT16_MAX &&
               HC_SYSTEM_OFF_FLASH_NUMERATOR > 0 &&
               HC_SYSTEM_OFF_FLASH_NUMERATOR <= UINT16_MAX &&
               HC_SYSTEM_OFF_FLASH_DENOMINATOR > 0 &&
               HC_SYSTEM_OFF_FLASH_DENOMINATOR <= UINT16_MAX,
               "System transition flash ratios must be positive uint16 values");

static uint16_t s_radius_x10[HC_LED_PIXEL_COUNT];
static uint16_t s_min_radius_x10;
static uint16_t s_max_radius_x10;
static bool s_geometry_ready;

static uint32_t integer_square_root(uint64_t value)
{
    uint64_t result = 0;
    uint64_t bit = 1ULL << 62;
    while (bit > value) bit >>= 2;
    while (bit) {
        if (value >= result + bit) {
            value -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)result;
}

esp_err_t hc_system_transition_init_geometry(void)
{
    if (s_geometry_ready) return ESP_OK;

    hc_led_geometry_point_t point;
    esp_err_t err = hc_led_geometry_get_position(0, &point);
    if (err != ESP_OK) return err;
    uint16_t min_x = point.x10, max_x = point.x10;
    uint16_t min_y = point.y10, max_y = point.y10;
    for (size_t i = 1; i < HC_LED_PIXEL_COUNT; i++) {
        err = hc_led_geometry_get_position(i, &point);
        if (err != ESP_OK) return err;
        if (point.x10 < min_x) min_x = point.x10;
        if (point.x10 > max_x) max_x = point.x10;
        if (point.y10 < min_y) min_y = point.y10;
        if (point.y10 > max_y) max_y = point.y10;
    }

    uint16_t minimum = UINT16_MAX, maximum = 0;
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; i++) {
        err = hc_led_geometry_get_position(i, &point);
        if (err != ESP_OK) return err;
        /* Doubled coordinates preserve a center between 0.1 mm map units. */
        int64_t dx = (int64_t)point.x10 * 2 - ((uint32_t)min_x + max_x);
        int64_t dy = (int64_t)point.y10 * 2 - ((uint32_t)min_y + max_y);
        uint64_t squared = (uint64_t)(dx * dx) + (uint64_t)(dy * dy);
        uint32_t root = integer_square_root(squared);
        if ((uint64_t)root * root < squared) root++;
        uint32_t radius = (root + 1U) / 2U;
        if (radius > UINT16_MAX) return ESP_ERR_INVALID_STATE;
        s_radius_x10[i] = (uint16_t)radius;
        if (radius < minimum) minimum = (uint16_t)radius;
        if (radius > maximum) maximum = (uint16_t)radius;
    }
    if (maximum == 0) return ESP_ERR_INVALID_STATE;
    s_min_radius_x10 = minimum;
    s_max_radius_x10 = maximum;
    s_geometry_ready = true;
    return ESP_OK;
}

static bool valid_frame(const hc_system_transition_frame_t *frame)
{
    return frame && (frame->stage == HC_SYSTEM_TRANSITION_CIRCLE ||
                     frame->stage == HC_SYSTEM_TRANSITION_FLASH ||
                     frame->stage == HC_SYSTEM_TRANSITION_BLEND);
}

static uint16_t brightness_progress(const hc_system_transition_frame_t *frame)
{
    if (!(frame->power_on ? HC_SYSTEM_ON_BRIGHTNESS_SMOOTH :
                           HC_SYSTEM_OFF_BRIGHTNESS_SMOOTH)) return frame->progress;
    uint64_t progress = frame->progress;
    uint64_t span = UINT16_MAX;
    return (uint16_t)((progress * progress * (3U * span - 2U * progress) +
                       span * span / 2U) / (span * span));
}

static uint8_t interpolate_brightness(uint8_t start, uint8_t end, uint16_t progress)
{
    return (uint8_t)(((uint32_t)start * (UINT16_MAX - progress) +
                      (uint32_t)end * progress + UINT16_MAX / 2U) / UINT16_MAX);
}

esp_err_t hc_system_transition_brightness(const hc_system_transition_frame_t *frame,
                                           uint8_t *out_brightness)
{
    if (!valid_frame(frame) || !out_brightness) return ESP_ERR_INVALID_ARG;
    if (frame->working_brightness == 0) {
        *out_brightness = 0;
        return ESP_OK;
    }
    uint32_t numerator = frame->power_on ? HC_SYSTEM_ON_FLASH_NUMERATOR :
                                         HC_SYSTEM_OFF_FLASH_NUMERATOR;
    uint32_t denominator = frame->power_on ? HC_SYSTEM_ON_FLASH_DENOMINATOR :
                                           HC_SYSTEM_OFF_FLASH_DENOMINATOR;
    uint32_t scaled = ((uint32_t)frame->working_brightness * numerator +
                       denominator / 2U) / denominator;
    uint8_t flash = (uint8_t)(scaled > UINT8_MAX ? UINT8_MAX : scaled);
    if (frame->stage == HC_SYSTEM_TRANSITION_FLASH) {
        *out_brightness = flash;
        return ESP_OK;
    }

    uint8_t start, end;
    if (frame->stage == HC_SYSTEM_TRANSITION_BLEND) {
        start = frame->power_on ? flash : frame->source_brightness;
        end = frame->working_brightness;
    } else {
        uint32_t base = frame->power_on ? frame->working_brightness : flash;
        uint32_t first = frame->power_on ? HC_SYSTEM_ON_CIRCLE_START_PERCENT :
                                         HC_SYSTEM_OFF_CIRCLE_START_PERCENT;
        uint32_t last = frame->power_on ? HC_SYSTEM_ON_CIRCLE_END_PERCENT :
                                        HC_SYSTEM_OFF_CIRCLE_END_PERCENT;
        start = (uint8_t)((base * first + 50U) / 100U);
        end = (uint8_t)((base * last + 50U) / 100U);
    }
    *out_brightness = interpolate_brightness(start, end, brightness_progress(frame));
    return ESP_OK;
}

esp_err_t hc_system_transition_render(uint8_t *grb, size_t pixel_count,
                                       const hc_system_transition_frame_t *frame)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !valid_frame(frame)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_geometry_ready) return ESP_ERR_INVALID_STATE;
    if (frame->working_brightness == 0) {
        memset(grb, 0, (HC_LED_PIXEL_COUNT * HC_LED_COLOR_BYTES_PER_PIXEL));
        return ESP_OK;
    }

    const uint8_t color[] = {
        frame->power_on ? HC_SYSTEM_ON_GREEN : HC_SYSTEM_OFF_GREEN,
        frame->power_on ? HC_SYSTEM_ON_RED : HC_SYSTEM_OFF_RED,
        frame->power_on ? HC_SYSTEM_ON_BLUE : HC_SYSTEM_OFF_BLUE,
    };
    bool blend_source = !frame->power_on && frame->stage == HC_SYSTEM_TRANSITION_BLEND;
    uint32_t edge = frame->power_on ? HC_SYSTEM_ON_EDGE_WIDTH_X10 :
                                     HC_SYSTEM_OFF_EDGE_WIDTH_X10;
    uint32_t full_radius = (uint32_t)s_max_radius_x10 + edge;
    uint32_t radius = full_radius;
    if (frame->stage == HC_SYSTEM_TRANSITION_CIRCLE) {
        if (frame->power_on) {
            uint32_t initial_radius = (uint32_t)s_min_radius_x10 + edge;
            radius = initial_radius + (uint32_t)(((uint64_t)(full_radius - initial_radius) *
                                                  frame->progress) / UINT16_MAX);
        } else {
            radius = (uint32_t)(((uint64_t)full_radius *
                                 (UINT16_MAX - frame->progress)) / UINT16_MAX);
        }
    }
    for (size_t i = 0; i < pixel_count; i++) {
        uint32_t mask = UINT16_MAX;
        if (frame->stage == HC_SYSTEM_TRANSITION_CIRCLE) {
            uint32_t distance = s_radius_x10[i];
            if (distance >= radius) mask = 0;
            else if (radius - distance < edge) {
                mask = (uint32_t)(((uint64_t)(radius - distance) * UINT16_MAX) / edge);
            }
        }
        for (size_t channel = 0; channel < HC_LED_COLOR_BYTES_PER_PIXEL; channel++) {
            size_t offset = i * HC_LED_COLOR_BYTES_PER_PIXEL + channel;
            if (blend_source) {
                grb[offset] = interpolate_brightness(grb[offset], color[channel], frame->progress);
            } else {
                grb[offset] = (uint8_t)(((uint32_t)color[channel] * mask +
                                        UINT16_MAX / 2U) / UINT16_MAX);
            }
        }
    }
    return ESP_OK;
}
