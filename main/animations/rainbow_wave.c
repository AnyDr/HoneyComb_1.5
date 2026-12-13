#include <stdbool.h>
#include <string.h>
#include "rainbow_wave.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define RAINBOW_POSITION_COUNT 35U
#define RAINBOW_INTEGRATION_PANELS 16U
#define RAINBOW_US_PER_SECOND 1000000U

_Static_assert(HC_RAINBOW_SMOOTHING_US > 0 &&
               HC_RAINBOW_SMOOTHING_US <= UINT64_MAX / (2U * 131072U),
               "Rainbow smoothing duration exceeds Q16 interpolation bounds");

typedef struct {
    uint32_t wavelength_q16;
    uint32_t velocity_q16;
} motion_t;

/* Nearest Q16.16 samples of 2.0 * 0.2^(position/34) lamp lengths and
 * 0.15 * 6.0^(position/34) lamp lengths/second. Change this local table when
 * tuning the mapping; no exponential calculation occurs during rendering. */
static const motion_t s_mapping[] = {
    {131072U, 9830U}, {125012U, 10362U}, {119232U, 10923U},
    {113720U, 11514U}, {108462U, 12137U}, {103448U, 12794U},
    {98665U, 13486U}, {94103U, 14216U}, {89752U, 14985U},
    {85603U, 15796U}, {81645U, 16651U}, {77870U, 17552U},
    {74270U, 18502U}, {70836U, 19503U}, {67561U, 20558U},
    {64438U, 21671U}, {61459U, 22843U}, {58617U, 24079U},
    {55907U, 25382U}, {53322U, 26756U}, {50857U, 28204U},
    {48506U, 29730U}, {46263U, 31339U}, {44124U, 33034U},
    {42084U, 34822U}, {40139U, 36706U}, {38283U, 38693U},
    {36513U, 40786U}, {34825U, 42993U}, {33215U, 45320U},
    {31679U, 47772U}, {30214U, 50357U}, {28817U, 53082U},
    {27485U, 55955U}, {26214U, 58982U},
};
_Static_assert(sizeof(s_mapping) / sizeof(s_mapping[0]) == RAINBOW_POSITION_COUNT,
               "Rainbow mapping must contain all 35 positions");

static const hc_animation_parameter_descriptor_t s_parameters[] = {
    {
        .id = HC_ANIMATION_PARAMETER_WAVE_DYNAMICS,
        .name = "Wave Dynamics",
        .units = "",
        .minimum = 0,
        .maximum = 34,
        .default_value = 17,
        .step = 1,
        .behavior = HC_ANIMATION_PARAMETER_CLAMP,
    }
};

typedef struct {
    bool active;
    bool smoothing;
    int32_t target_position;
    int64_t ramp_started_us;
    int64_t last_elapsed_us;
    uint32_t base_phase;
    uint32_t ramp_phase;
    motion_t start;
    motion_t target;
    hc_rainbow_wave_snapshot_t snapshot;
} rainbow_runtime_t;

static rainbow_runtime_t s_runtime;
static uint16_t s_min_x10;
static uint16_t s_max_x10;
static bool s_geometry_ready;

static esp_err_t initialize_geometry(void)
{
    if (s_geometry_ready) return ESP_OK;
    hc_led_geometry_point_t point;
    esp_err_t err = hc_led_geometry_get_position(0, &point);
    if (err != ESP_OK) return err;
    uint16_t minimum = point.x10, maximum = point.x10;
    for (size_t i = 1; i < HC_LED_PIXEL_COUNT; i++) {
        err = hc_led_geometry_get_position(i, &point);
        if (err != ESP_OK) return err;
        if (point.x10 < minimum) minimum = point.x10;
        if (point.x10 > maximum) maximum = point.x10;
    }
    if (minimum == maximum) return ESP_ERR_INVALID_STATE;
    s_min_x10 = minimum;
    s_max_x10 = maximum;
    s_geometry_ready = true;
    return ESP_OK;
}

esp_err_t hc_rainbow_wave_get_mapping(int32_t position, uint32_t *out_wavelength_q16,
                                      uint32_t *out_velocity_q16)
{
    if (position < 0 || position >= (int32_t)RAINBOW_POSITION_COUNT ||
        !out_wavelength_q16 || !out_velocity_q16) return ESP_ERR_INVALID_ARG;
    *out_wavelength_q16 = s_mapping[position].wavelength_q16;
    *out_velocity_q16 = s_mapping[position].velocity_q16;
    return ESP_OK;
}

static uint64_t frequency_q32(motion_t motion)
{
    return ((uint64_t)motion.velocity_q16 << 32) / motion.wavelength_q16;
}

/* Compute floor(numerator * time / denominator) modulo one Q32 cycle.
 * Splitting the time and fractional product avoids overflow at long uptimes. */
static uint32_t phase_fraction(uint64_t numerator, uint64_t time, uint32_t denominator)
{
    uint64_t whole = time / denominator;
    uint64_t remainder = time % denominator;
    uint64_t integral = (uint64_t)(uint32_t)numerator * (uint32_t)whole;
    uint64_t fraction = (numerator / denominator) * remainder +
                        ((numerator % denominator) * remainder) / denominator;
    return (uint32_t)integral + (uint32_t)fraction;
}

static uint32_t interpolate_motion(uint32_t start, uint32_t end, uint64_t elapsed)
{
    uint64_t duration = HC_RAINBOW_SMOOTHING_US;
    return (uint32_t)(((uint64_t)start * (duration - elapsed) +
                       (uint64_t)end * elapsed + duration / 2U) / duration);
}

static motion_t motion_at(motion_t start, motion_t target, uint64_t elapsed)
{
    return (motion_t){
        .wavelength_q16 = interpolate_motion(start.wavelength_q16, target.wavelength_q16,
                                             elapsed),
        .velocity_q16 = interpolate_motion(start.velocity_q16, target.velocity_q16, elapsed),
    };
}

/* Integrate from a fixed ramp origin, rather than between delivered frames.
 * Sixteen Simpson panels bound work after a stall and avoid frame-rate drift. */
static uint32_t ramp_phase(motion_t start, motion_t target, uint64_t elapsed)
{
    uint64_t sum = 0;
    for (unsigned i = 0; i <= RAINBOW_INTEGRATION_PANELS; i++) {
        uint64_t offset = elapsed * i / RAINBOW_INTEGRATION_PANELS;
        unsigned weight = (i == 0 || i == RAINBOW_INTEGRATION_PANELS) ? 1U :
                           (i % 2U ? 4U : 2U);
        sum += frequency_q32(motion_at(start, target, offset)) * weight;
    }
    return phase_fraction(sum, elapsed,
                          3U * RAINBOW_INTEGRATION_PANELS * RAINBOW_US_PER_SECOND);
}

static hc_rainbow_wave_snapshot_t evaluate_snapshot(int64_t elapsed_us)
{
    uint64_t elapsed = (uint64_t)(elapsed_us - s_runtime.ramp_started_us);
    motion_t motion = s_runtime.target;
    uint32_t phase = s_runtime.base_phase;
    if (!s_runtime.smoothing) {
        phase += phase_fraction(frequency_q32(motion), elapsed, RAINBOW_US_PER_SECOND);
    } else if (elapsed < (uint64_t)HC_RAINBOW_SMOOTHING_US) {
        motion = motion_at(s_runtime.start, s_runtime.target, elapsed);
        phase += ramp_phase(s_runtime.start, s_runtime.target, elapsed);
    } else {
        phase += s_runtime.ramp_phase;
        phase += phase_fraction(frequency_q32(motion),
                                 elapsed - HC_RAINBOW_SMOOTHING_US,
                                 RAINBOW_US_PER_SECOND);
    }
    return (hc_rainbow_wave_snapshot_t){
        .phase_cycles_q32 = phase,
        .wavelength_q16 = motion.wavelength_q16,
        .velocity_q16 = motion.velocity_q16,
    };
}

esp_err_t hc_rainbow_wave_activate(int32_t dynamics, int64_t elapsed_us)
{
    if (dynamics < 0 || dynamics >= (int32_t)RAINBOW_POSITION_COUNT || elapsed_us < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = initialize_geometry();
    if (err != ESP_OK) return err;
    motion_t motion = s_mapping[dynamics];
    s_runtime = (rainbow_runtime_t){
        .active = true,
        .target_position = dynamics,
        .ramp_started_us = elapsed_us,
        .last_elapsed_us = elapsed_us,
        .start = motion,
        .target = motion,
        .snapshot = {0, motion.wavelength_q16, motion.velocity_q16},
    };
    return ESP_OK;
}

esp_err_t hc_rainbow_wave_advance(int32_t dynamics, int64_t elapsed_us)
{
    if (dynamics < 0 || dynamics >= (int32_t)RAINBOW_POSITION_COUNT || elapsed_us < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_runtime.active) return ESP_ERR_INVALID_STATE;
    if (elapsed_us < s_runtime.last_elapsed_us) return ESP_ERR_INVALID_ARG;
    hc_rainbow_wave_snapshot_t snapshot = evaluate_snapshot(elapsed_us);
    if (dynamics != s_runtime.target_position) {
        s_runtime.base_phase = snapshot.phase_cycles_q32;
        s_runtime.start = (motion_t){snapshot.wavelength_q16, snapshot.velocity_q16};
        s_runtime.target = s_mapping[dynamics];
        s_runtime.target_position = dynamics;
        s_runtime.ramp_started_us = elapsed_us;
        s_runtime.smoothing = s_runtime.start.wavelength_q16 != s_runtime.target.wavelength_q16 ||
                              s_runtime.start.velocity_q16 != s_runtime.target.velocity_q16;
        s_runtime.ramp_phase = s_runtime.smoothing
            ? ramp_phase(s_runtime.start, s_runtime.target, HC_RAINBOW_SMOOTHING_US) : 0;
    }
    s_runtime.snapshot = snapshot;
    s_runtime.last_elapsed_us = elapsed_us;
    return ESP_OK;
}

esp_err_t hc_rainbow_wave_get_snapshot(hc_rainbow_wave_snapshot_t *out_snapshot)
{
    if (!out_snapshot) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active) return ESP_ERR_INVALID_STATE;
    *out_snapshot = s_runtime.snapshot;
    return ESP_OK;
}

static void render_hue(uint32_t hue, uint8_t *grb)
{
    uint64_t scaled = (uint64_t)hue * 6U;
    unsigned sector = (unsigned)(scaled >> 32);
    uint8_t rising = (uint8_t)((((scaled & UINT32_MAX) * UINT8_MAX) + (1ULL << 31)) >> 32);
    uint8_t falling = (uint8_t)(UINT8_MAX - rising);
    switch (sector) {
    case 0: grb[0] = rising; grb[1] = UINT8_MAX; grb[2] = 0; break;
    case 1: grb[0] = UINT8_MAX; grb[1] = falling; grb[2] = 0; break;
    case 2: grb[0] = UINT8_MAX; grb[1] = 0; grb[2] = rising; break;
    case 3: grb[0] = falling; grb[1] = 0; grb[2] = UINT8_MAX; break;
    case 4: grb[0] = 0; grb[1] = rising; grb[2] = UINT8_MAX; break;
    default: grb[0] = 0; grb[1] = UINT8_MAX; grb[2] = falling; break;
    }
}

esp_err_t hc_rainbow_wave_render_snapshot(uint8_t *grb, size_t pixel_count,
                                          const hc_rainbow_wave_snapshot_t *snapshot)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot->wavelength_q16 < s_mapping[RAINBOW_POSITION_COUNT - 1U].wavelength_q16 ||
        snapshot->wavelength_q16 > s_mapping[0].wavelength_q16 ||
        snapshot->velocity_q16 < s_mapping[0].velocity_q16 ||
        snapshot->velocity_q16 > s_mapping[RAINBOW_POSITION_COUNT - 1U].velocity_q16) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = initialize_geometry();
    if (err != ESP_OK) return err;
    uint32_t span = (uint32_t)s_max_x10 - s_min_x10;
    for (size_t i = 0; i < pixel_count; i++) {
        hc_led_geometry_point_t point;
        err = hc_led_geometry_get_position(i, &point);
        if (err != ESP_OK) return err;
        int64_t centered_x = (int64_t)point.x10 * 2 - ((uint32_t)s_min_x10 + s_max_x10);
        int64_t normalized_q16 = centered_x * 32768LL / span;
        int64_t spatial_phase = (normalized_q16 * 4294967296LL) / snapshot->wavelength_q16;
        uint32_t hue = (uint32_t)spatial_phase - snapshot->phase_cycles_q32;
        render_hue(hue, grb + i * HC_LED_COLOR_BYTES_PER_PIXEL);
    }
    return ESP_OK;
}

static esp_err_t render_rainbow_wave(uint8_t *grb, size_t pixel_count,
                                     const int32_t *parameter_values,
                                     size_t parameter_count, int64_t elapsed_us)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !parameter_values ||
        parameter_count != 1 || elapsed_us < 0) return ESP_ERR_INVALID_ARG;
    esp_err_t err = hc_rainbow_wave_advance(parameter_values[0], elapsed_us);
    if (err != ESP_OK) return err;
    hc_rainbow_wave_snapshot_t snapshot;
    err = hc_rainbow_wave_get_snapshot(&snapshot);
    if (err != ESP_OK) return err;
    return hc_rainbow_wave_render_snapshot(grb, pixel_count, &snapshot);
}

/* The generic lifecycle copies the same V1.0 Q32 pose without alignment
 * assumptions about the caller's byte storage. */
static esp_err_t capture_pose(uint8_t *out, size_t size)
{
    if (!out || size != sizeof(hc_rainbow_wave_snapshot_t)) return ESP_ERR_INVALID_ARG;
    hc_rainbow_wave_snapshot_t pose;
    const esp_err_t err = hc_rainbow_wave_get_snapshot(&pose);
    if (err == ESP_OK) memcpy(out, &pose, sizeof(pose));
    return err;
}

static esp_err_t render_frozen(uint8_t *grb, size_t count,
                               const uint8_t *data, size_t size)
{
    if (!data || size != sizeof(hc_rainbow_wave_snapshot_t)) return ESP_ERR_INVALID_ARG;
    hc_rainbow_wave_snapshot_t pose;
    memcpy(&pose, data, sizeof(pose));
    return hc_rainbow_wave_render_snapshot(grb, count, &pose);
}

const hc_animation_descriptor_t hc_animation_rainbow_wave = {
    .id = HC_ANIMATION_RAINBOW_WAVE,
    .name = "Rainbow Wave",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters) / sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_WAVE_DYNAMICS,
    .frame_interval_us = HC_RAINBOW_FRAME_INTERVAL_US,
    .render = render_rainbow_wave,
    .snapshot_size = sizeof(hc_rainbow_wave_snapshot_t),
    .activate = hc_rainbow_wave_activate,
    .capture = capture_pose,
    .render_frozen = render_frozen,
};
