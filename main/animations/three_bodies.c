/* Three Bodies v1.0 -- HoneyComb Animation Collection.
 * Three precessing orbits, colored halos and fading analytical trails.
 * No physical N-body simulation. Logical GRB; virtual-time snapshot.
 */
#include "animation_config.h"
#if HC_ENABLE_THREE_BODIES

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "three_bodies.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define TB_FRAME_US       33333U
#define TB_SMOOTH_US      500000ULL
#define TB_Q16            65536U
#define TB_MAX_LEVEL      34U
#define TB_MAX_ELAPSED_US ((uint64_t)INT64_MAX / 16U)
#define TB_MAX_SPAN       30000U

_Static_assert(HC_LED_PIXEL_COUNT == 888U, "Expected HoneyComb map");
_Static_assert(HC_LED_COLOR_BYTES_PER_PIXEL == 3U, "Expected GRB");
_Static_assert(HC_LED_GEOMETRY_UNITS_PER_MM == 10U, "Expected 0.1 mm geometry");

/* Speed: 0.4 * 6.25^(level/34), Q16.16. */
static const uint32_t s_rates[] = {
    26214U, 27666U, 29198U, 30815U, 32522U, 34323U, 36223U,
    38229U, 40346U, 42581U, 44939U, 47428U, 50054U, 52826U,
    55751U, 58839U, 62097U, 65536U, 69165U, 72996U, 77038U,
    81304U, 85807U, 90559U, 95574U, 100866U, 106452U, 112347U,
    118569U, 125135U, 132065U, 139378U, 147097U, 155243U, 163840U,
};
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == TB_MAX_LEVEL+1U,
               "Expected 35 orbit levels");

static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_THREE_BODIES_PRIMARY,
    .name = "Orbit Speed", .units = "", .minimum = 0, .maximum = TB_MAX_LEVEL,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
} tb_pose_t;
_Static_assert(sizeof(tb_pose_t) == 8U, "Unexpected Three Bodies pose layout");
_Static_assert(sizeof(tb_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Three Bodies pose exceeds engine snapshot capacity");

typedef struct {
    bool active;
    bool prepared;
    uint32_t target;
    uint32_t start_rate;
    uint64_t origin_us;
    uint64_t base_clock_us;
    uint64_t last_elapsed_us;
    tb_pose_t pose;
} tb_runtime_t;
static tb_runtime_t s_runtime;

static uint32_t interpolate(uint32_t a, uint32_t b, uint64_t dt)
{
    if (dt >= TB_SMOOTH_US) return b;
    return (uint32_t)(((uint64_t)a*(TB_SMOOTH_US-dt) +
                       (uint64_t)b*dt + TB_SMOOTH_US/2U)/TB_SMOOTH_US);
}

/* Integrate the linear speed ramp from its fixed origin. No per-frame
 * accumulation, so skipped frames cannot cause motion drift. */
static uint64_t integrated_us(uint64_t dt)
{
    const uint64_t ramp = dt < TB_SMOOTH_US ? dt : TB_SMOOTH_US;
    const uint32_t target = s_rates[s_runtime.target];
    const int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    const int64_t area = (int64_t)s_runtime.start_rate*(int64_t)ramp +
        diff*(int64_t)ramp*(int64_t)ramp/(int64_t)(2U*TB_SMOOTH_US);
    const uint64_t rest = dt-ramp;
    return (uint64_t)area/TB_Q16 + (rest/TB_Q16)*target +
           ((rest%TB_Q16)*target)/TB_Q16;
}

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


#define TB_BODIES 3U
#define TB_SAMPLES 7U
#define TB_TAIL_STEP_US 140000U

/* One body = independent orbital period, slow precession and color. */
typedef struct {
    uint32_t orbit_us, drift_us;
    uint16_t phase, drift_phase;
    uint8_t ax_pct, ay_pct;
    uint8_t r, g, b;
    bool reverse;
} tb_body_t;
static const tb_body_t s_bodies[TB_BODIES] = {
    {  9000000U, 23000000U,     0U,  8192U, 37U, 31U,  18U, 185U, 255U, false },
    { 11700000U, 31000000U, 21845U, 30000U, 30U, 38U, 255U,  92U,   8U, true  },
    { 14700000U, 27000000U, 43690U, 50000U, 39U, 28U, 220U,  20U, 255U, false },
};
/* Radii in tenths of mm. Bright head, progressively tapered trail. */
static const uint16_t s_radius[TB_SAMPLES] = {1600U, 1200U, 1100U, 980U, 850U, 720U, 600U};
static const uint8_t s_strength[TB_SAMPLES] = {255U, 184U, 145U, 108U, 76U, 45U, 20U};
static bool s_geometry_ready;
static int32_t s_center_x, s_center_y, s_span_x, s_span_y;

typedef struct {
    int32_t x, y;
} tb_point_t;

static esp_err_t initialize_geometry(void)
{
    if (s_geometry_ready) return ESP_OK;
    uint32_t min_x = UINT16_MAX, min_y = UINT16_MAX, max_x = 0, max_y = 0;
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err = hc_led_geometry_get_position(i, &p);
        if (err != ESP_OK) return err;
        if (p.x10 < min_x) min_x = p.x10;
        if (p.y10 < min_y) min_y = p.y10;
        if (p.x10 > max_x) max_x = p.x10;
        if (p.y10 > max_y) max_y = p.y10;
    }
    if (max_x == min_x || max_y == min_y || max_x-min_x > TB_MAX_SPAN ||
        max_y-min_y > TB_MAX_SPAN) return ESP_ERR_INVALID_STATE;
    s_span_x = (int32_t)(max_x-min_x);
    s_span_y = (int32_t)(max_y-min_y);
    s_center_x = (int32_t)((min_x+max_x)/2U);
    s_center_y = (int32_t)((min_y+max_y)/2U);
    s_geometry_ready = true;
    return ESP_OK;
}

static int32_t sine_q15(uint16_t phase)
{
    const uint32_t index = (uint32_t)phase >> 8;
    const int32_t a = s_sine[index];
    const int32_t b = s_sine[(index+1U)&255U];
    return a + (b-a)*(int32_t)(phase&255U)/256;
}

/* Past trajectory is analytically defined even before activation, avoiding
 * a trail pop at t=0. Modulo subtraction avoids unsigned clock underflow. */
static uint16_t phase_at(uint64_t clock, uint32_t lag, uint32_t period,
                         uint16_t offset, bool reverse)
{
    const uint32_t t = (uint32_t)((clock%period+period-lag%period)%period);
    const uint32_t phase = (uint32_t)(((uint64_t)t*TB_Q16)/period);
    return (uint16_t)(reverse ? (uint32_t)offset+TB_Q16-phase : (uint32_t)offset+phase);
}

static tb_point_t position_at(const tb_body_t *body, uint64_t clock, uint32_t lag)
{
    const uint16_t p = phase_at(clock,lag,body->orbit_us,body->phase,body->reverse);
    const uint16_t d = phase_at(clock,lag,body->drift_us,body->drift_phase,false);
    /* Modulated elliptical orbits, with a slow wandering center.
     * Total excursion <= 47% of either map dimension. */
    const int32_t ax = s_span_x*(int32_t)body->ax_pct/100;
    const int32_t ay = s_span_y*(int32_t)body->ay_pct/100;
    const int32_t dx = s_span_x*8/100;
    const int32_t dy = s_span_y*8/100;
    return (tb_point_t){
        .x = s_center_x + ax*sine_q15((uint16_t)(p+16384U))/32768 + dx*sine_q15(d)/32768,
        .y = s_center_y + ay*sine_q15(p)/32768 + dy*sine_q15((uint16_t)(d+16384U))/32768,
    };
}

static uint32_t smooth_u8(uint32_t u)
{
    return (u*u*(765U-2U*u)+32512U)/65025U;
}

static uint32_t field(hc_led_geometry_point_t p, tb_point_t center,
                      uint32_t radius, uint32_t strength)
{
    const int32_t dx = (int32_t)p.x10-center.x;
    const int32_t dy = (int32_t)p.y10-center.y;
    if (dx <= -(int32_t)radius || dx >= (int32_t)radius ||
        dy <= -(int32_t)radius || dy >= (int32_t)radius) return 0;
    const uint32_t d2 = (uint32_t)(dx*dx)+(uint32_t)(dy*dy);
    const uint32_t r2 = radius*radius;
    if (d2 >= r2) return 0;
    const uint32_t u = (r2-d2)*255U/r2;
    return (smooth_u8(u)*strength+127U)/255U;
}

static uint8_t sat_u8(uint32_t v)
{
    return (uint8_t)(v > 255U ? 255U : v);
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const tb_pose_t *pose)
{
    if (!s_geometry_ready) return ESP_ERR_INVALID_STATE;
    /* 168 B local coordinates; no extra framebuffer or heap allocation. */
    tb_point_t positions[TB_BODIES][TB_SAMPLES];
    for (size_t k = 0; k < TB_BODIES; ++k) {
        for (size_t j = 0; j < TB_SAMPLES; ++j) {
            positions[k][j] = position_at(&s_bodies[k],pose->clock_us,
                                          (uint32_t)j*TB_TAIL_STEP_US);
        }
    }
    for (size_t i = 0; i < count; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err = hc_led_geometry_get_position(i,&p);
        if (err != ESP_OK) return err;
        uint32_t r = 0, g = 0, b = 0;
        for (size_t k = 0; k < TB_BODIES; ++k) {
            const tb_body_t *body = &s_bodies[k];
            uint32_t intensity = 0;
            /* Maximum within one body's samples avoids trail self-saturation.
             * Different bodies mix additively when they pass one another. */
            for (size_t j = 0; j < TB_SAMPLES; ++j) {
                const uint32_t v = field(p,positions[k][j],s_radius[j],s_strength[j]);
                if (v > intensity) intensity = v;
            }
            /* Compact white-hot nucleus over the colored halo. */
            const uint32_t core = field(p,positions[k][0],650U,125U);
            r += (intensity*body->r+127U)/255U + core*(255U-body->r)/255U;
            g += (intensity*body->g+127U)/255U + core*(255U-body->g)/255U;
            b += (intensity*body->b+127U)/255U + core*(255U-body->b)/255U;
        }
        uint8_t *out = grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0] = sat_u8(g);
        out[1] = sat_u8(r);
        out[2] = sat_u8(b);
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value >= 0 && value <= (int32_t)TB_MAX_LEVEL && elapsed_us >= 0 &&
           (uint64_t)elapsed_us <= TB_MAX_ELAPSED_US;
}

static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value, elapsed_us)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = initialize_geometry();
    if (err != ESP_OK) return err;
    const uint32_t pos = (uint32_t)primary_value;
    s_runtime = (tb_runtime_t){
        .active = true, .target = pos, .start_rate = s_rates[pos],
        .origin_us = (uint64_t)elapsed_us,
        .last_elapsed_us = (uint64_t)elapsed_us,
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
    const uint64_t now = (uint64_t)elapsed_us;
    if (now < s_runtime.last_elapsed_us) return ESP_ERR_INVALID_ARG;
    const uint64_t dt = now-s_runtime.origin_us;
    const tb_pose_t pose = {
        .clock_us = s_runtime.base_clock_us + integrated_us(dt),
    };
    esp_err_t err = render_pose(grb,pixel_count,&pose);
    if (err != ESP_OK) return err;
    const uint32_t target = (uint32_t)parameter_values[0];
    /* Retarget at the current pose, preserving phase. */
    if (target != s_runtime.target) {
        s_runtime.start_rate = interpolate(s_runtime.start_rate,s_rates[s_runtime.target],dt);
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
    if (!out_snapshot || snapshot_size != sizeof(tb_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(tb_pose_t));
    return ESP_OK;
}

static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size != sizeof(tb_pose_t)) return ESP_ERR_INVALID_ARG;
    tb_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}

const hc_animation_descriptor_t hc_animation_three_bodies = {
    .id = HC_ANIMATION_THREE_BODIES,
    .name = "Three Bodies",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_THREE_BODIES_PRIMARY,
    .frame_interval_us = TB_FRAME_US,
    .render = render,
    .snapshot_size = sizeof(tb_pose_t),
    .activate = activate,
    .capture = capture,
    .render_frozen = render_frozen,
};
#endif /* HC_ENABLE_THREE_BODIES */
