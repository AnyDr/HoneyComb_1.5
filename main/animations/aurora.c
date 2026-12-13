/* Aurora v1.0 -- HoneyComb Animation Collection.
 * Three drifting XY auroral curtains; integer-only normalized GRB.
 * Main-task-only runtime; frozen pose stores virtual time in microseconds.
 */
#include "animation_config.h"
#if HC_ENABLE_AURORA

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "aurora.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define AU_FRAME_US          33333U
#define AU_SMOOTH_US         500000ULL
#define AU_Q16               65536U
#define AU_MAX_ACTIVITY      34U
#define AU_MAX_ELAPSED_US    ((uint64_t)INT64_MAX / 16U)
#define AU_RIBBON_COUNT 3U
#define AU_BG_R 2U
#define AU_BG_G 1U
#define AU_BG_B 9U

_Static_assert(HC_LED_PIXEL_COUNT == 888U, "Expected HoneyComb map");
_Static_assert(HC_LED_COLOR_BYTES_PER_PIXEL == 3U, "Expected GRB");
_Static_assert(HC_LED_GEOMETRY_UNITS_PER_MM == 10U, "Expected 0.1 mm geometry");

/* 0.4 * 6.25^(activity/34), Q16.16. Midpoint = 1.0. */
static const uint32_t s_rates[] = {
    26214U, 27666U, 29198U, 30815U, 32522U, 34323U, 36223U,
    38229U, 40346U, 42581U, 44939U, 47428U, 50054U, 52826U,
    55751U, 58839U, 62097U, 65536U, 69165U, 72996U, 77038U,
    81304U, 85807U, 90559U, 95574U, 100866U, 106452U, 112347U,
    118569U, 125135U, 132065U, 139378U, 147097U, 155243U, 163840U,
};
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == AU_MAX_ACTIVITY+1U,
               "Expected 35 activity rates");

/* One full sine cycle in Q15, with linear interpolation. */
static const int16_t s_sine[256] = {
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739,
    9512, 10278, 11039, 11793, 12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594, 23170, 23731, 24279, 24811,
    25329, 25832, 26319, 26790, 27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971, 32137, 32285, 32412, 32521,
    32609, 32678, 32728, 32757, 32767, 32757, 32728, 32678, 32609, 32521, 32412, 32285,
    32137, 31971, 31785, 31580, 31356, 31113, 30852, 30571, 30273, 29956, 29621, 29268,
    28898, 28510, 28105, 27683, 27245, 26790, 26319, 25832, 25329, 24811, 24279, 23731,
    23170, 22594, 22005, 21403, 20787, 20159, 19519, 18868, 18204, 17530, 16846, 16151,
    15446, 14732, 14010, 13279, 12539, 11793, 11039, 10278, 9512, 8739, 7962, 7179,
    6393, 5602, 4808, 4011, 3212, 2410, 1608, 804, 0, -804, -1608, -2410,
    -3212, -4011, -4808, -5602, -6393, -7179, -7962, -8739, -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530, -18204, -18868, -19519, -20159,
    -20787, -21403, -22005, -22594, -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790,
    -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956, -30273, -30571, -30852, -31113,
    -31356, -31580, -31785, -31971, -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285, -32137, -31971, -31785, -31580,
    -31356, -31113, -30852, -30571, -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683,
    -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731, -23170, -22594, -22005, -21403,
    -20787, -20159, -19519, -18868, -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278, -9512, -8739, -7962, -7179, -6393, -5602, -4808, -4011,
    -3212, -2410, -1608, -804,
};

static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_AURORA_PRIMARY,
    .name = "Activity", .units = "", .minimum = 0, .maximum = AU_MAX_ACTIVITY,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
} au_pose_t;
_Static_assert(sizeof(au_pose_t) == 8U, "Unexpected Aurora pose layout");
_Static_assert(sizeof(au_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Aurora pose exceeds engine snapshot capacity");

typedef struct {
    bool active;
    bool prepared;
    uint32_t target;
    uint32_t start_rate;
    uint64_t origin_us;
    uint64_t base_clock_us;
    uint64_t last_elapsed_us;
    au_pose_t pose;
} au_runtime_t;
static au_runtime_t s_runtime;

static uint32_t rate_at(uint64_t dt)
{
    uint32_t target = s_rates[s_runtime.target];
    if (dt >= AU_SMOOTH_US) return target;
    return (uint32_t)(((uint64_t)s_runtime.start_rate * (AU_SMOOTH_US-dt) +
                       (uint64_t)target * dt + AU_SMOOTH_US/2U) / AU_SMOOTH_US);
}

/* Integrate from a fixed ramp origin, independent of delivered frame count.
 * The elapsed bound and rate table keep all intermediate products in range. */
static uint64_t integrated_us(uint64_t dt)
{
    uint64_t ramp = dt < AU_SMOOTH_US ? dt : AU_SMOOTH_US;
    uint32_t target = s_rates[s_runtime.target];
    int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    int64_t area = (int64_t)s_runtime.start_rate * (int64_t)ramp +
        diff * (int64_t)ramp * (int64_t)ramp / (int64_t)(2U*AU_SMOOTH_US);
    uint64_t rest = dt - ramp;
    return (uint64_t)area / AU_Q16 + (rest / AU_Q16)*target +
           ((rest % AU_Q16)*target)/AU_Q16;
}

/* Spatial phase is Q16 turns. Geometry remains in tenths of a mm.
 * Time phases are calculated once per ribbon per frame. */
static uint32_t time_phase(uint64_t t, uint32_t period_us, uint16_t offset)
{
    return ((uint32_t)(((t % period_us)*AU_Q16)/period_us)+offset)&65535U;
}

static int32_t wave(uint32_t phase)
{
    phase &= 65535U;
    uint32_t index = phase >> 8;
    int32_t f = (int32_t)(phase & 255U);
    return (s_sine[index]*(256-f)+s_sine[(index+1U)&255U]*f)/256;
}

static uint32_t wave_u8(uint32_t phase)
{
    return (uint32_t)(wave(phase)+32767)*255U/65534U;
}

/* Three slowly drifting curtains. Coordinates, widths and amplitudes in
 * 0.1 mm; spatial frequencies in Q16 turns per geometry unit.
 * Core and rim colours are RGB, converted to GRB only at the output. */
typedef struct {
    int32_t y, amplitude_a, amplitude_b;
    uint32_t half_width, gain;
    uint32_t k_a, k_b, k_ray;
    uint32_t period_a, period_b, period_ray;
    uint16_t phase_a, phase_b, phase_ray;
    uint8_t core[3], rim[3];
} au_ribbon_t;
static const au_ribbon_t s_ribbons[AU_RIBBON_COUNT] = {
    { 2900, 1150, 550, 1850U, 222U, 5U, 2U, 24U,
      23000000U, 37000000U, 11000000U, 12000U,  3000U, 14000U,
      {  8, 255, 105}, {  5, 135, 220}},
    { 5200, 1050, 720, 2050U, 184U, 4U, 7U, 31U,
      31000000U, 43000000U, 15000000U, 40000U, 28000U, 52000U,
      {  5, 210, 220}, { 35,  28, 255}},
    { 6900,  950, 490, 1700U, 150U, 6U, 3U, 19U,
      37000000U, 29000000U, 19000000U, 24000U, 49000U,  6000U,
      {140,  24, 245}, { 40,  12, 125}},
};

typedef struct {
    uint32_t a, b, ray;
} au_phase_t;

static uint32_t smooth_u8(uint32_t x)
{
    /* x in [0,255]; smoothstep with rounded integer arithmetic. */
    return (x*x*(765U-2U*x)+32512U)/65025U;
}

static uint32_t mix_u8(uint32_t a, uint32_t b, uint32_t t)
{
    return (a*(255U-t)+b*t+127U)/255U;
}

static uint8_t sat_u8(uint32_t v)
{
    return (uint8_t)(v>255U?255U:v);
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const au_pose_t *pose)
{
    au_phase_t phases[AU_RIBBON_COUNT];
    for (unsigned j=0; j<AU_RIBBON_COUNT; ++j) {
        const au_ribbon_t *s=&s_ribbons[j];
        phases[j]=(au_phase_t){
            .a=time_phase(pose->clock_us,s->period_a,s->phase_a),
            .b=time_phase(pose->clock_us,s->period_b,s->phase_b),
            .ray=time_phase(pose->clock_us,s->period_ray,s->phase_ray),
        };
    }
    for (size_t i=0; i<count; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        uint32_t x=p.x10;
        int32_t y=p.y10;
        uint32_t r=AU_BG_R, g=AU_BG_G, b=AU_BG_B;
        for (unsigned j=0; j<AU_RIBBON_COUNT; ++j) {
            const au_ribbon_t *s=&s_ribbons[j];
            const au_phase_t *q=&phases[j];
            uint32_t pa=x*s->k_a+q->a;
            uint32_t pb=x*s->k_b-q->b;
            int32_t center=s->y+wave(pa)*s->amplitude_a/32767+
                                 wave(pb)*s->amplitude_b/32767;
            int32_t dy=y-center;
            uint32_t dist=(uint32_t)(dy<0?-dy:dy);
            if (dist>=s->half_width) continue;
            uint32_t edge=dist*255U/s->half_width;
            uint32_t envelope=smooth_u8(255U-edge);
            /* Soft filaments running through the curtains; no hard strobes. */
            uint32_t ray=wave_u8(x*s->k_ray+q->ray+
                                (uint32_t)(wave(pb)*2));
            uint32_t glow=160U+ray*95U/255U;
            uint32_t strength=(envelope*s->gain+127U)/255U;
            strength=(strength*glow+127U)/255U;
            uint32_t tint=smooth_u8(edge);
            r+=(mix_u8(s->core[0],s->rim[0],tint)*strength+127U)/255U;
            g+=(mix_u8(s->core[1],s->rim[1],tint)*strength+127U)/255U;
            b+=(mix_u8(s->core[2],s->rim[2],tint)*strength+127U)/255U;
        }
        uint8_t *out=grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0]=sat_u8(g); out[1]=sat_u8(r); out[2]=sat_u8(b);
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value >= 0 && value <= (int32_t)AU_MAX_ACTIVITY && elapsed_us >= 0 &&
           (uint64_t)elapsed_us <= AU_MAX_ELAPSED_US;
}

static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value,elapsed_us)) return ESP_ERR_INVALID_ARG;
    uint32_t pos = (uint32_t)primary_value;
    s_runtime = (au_runtime_t){
        .active = true, .target = pos, .start_rate = s_rates[pos],
        .origin_us = (uint64_t)elapsed_us, .last_elapsed_us = (uint64_t)elapsed_us,
    };
    return ESP_OK;
}

static esp_err_t render(uint8_t *grb, size_t pixel_count,
                        const int32_t *parameter_values, size_t parameter_count,
                        int64_t elapsed_us)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !parameter_values ||
        parameter_count != 1U || !valid_args(parameter_values[0],elapsed_us))
        return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active) return ESP_ERR_INVALID_STATE;
    uint64_t now = (uint64_t)elapsed_us;
    if (now < s_runtime.last_elapsed_us) return ESP_ERR_INVALID_ARG;
    uint64_t dt = now-s_runtime.origin_us;
    au_pose_t pose = { .clock_us = s_runtime.base_clock_us + integrated_us(dt) };
    esp_err_t err = render_pose(grb,pixel_count,&pose);
    if (err != ESP_OK) return err;
    /* Retarget only after successful preparation. Current position is unchanged
     * at the command instant, including when a ramp is already in progress. */
    uint32_t target = (uint32_t)parameter_values[0];
    if (target != s_runtime.target) {
        s_runtime.start_rate = rate_at(dt);
        s_runtime.base_clock_us = pose.clock_us;
        s_runtime.origin_us = now;
        s_runtime.target = target;
    }
    s_runtime.pose = pose;
    s_runtime.last_elapsed_us = now;
    s_runtime.prepared = true;
    return ESP_OK;
}

static esp_err_t capture(uint8_t *out_snapshot, size_t snapshot_size)
{
    if (!out_snapshot || snapshot_size != sizeof(au_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(au_pose_t));
    return ESP_OK;
}

static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size != sizeof(au_pose_t)) return ESP_ERR_INVALID_ARG;
    au_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}

const hc_animation_descriptor_t hc_animation_aurora = {
    .id = HC_ANIMATION_AURORA,
    .name = "Aurora",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_AURORA_PRIMARY,
    .frame_interval_us = AU_FRAME_US,
    .render = render,
    .snapshot_size = sizeof(au_pose_t),
    .activate = activate,
    .capture = capture,
    .render_frozen = render_frozen,
};
#endif /* HC_ENABLE_AURORA */
