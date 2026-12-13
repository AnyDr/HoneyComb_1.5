/* Red Alert v2.0 -- HoneyComb Animation Collection.
 * Single saturated-red radial alarm pulse: center -> rim -> center.
 * Logical GRB output; physical channel order and brightness belong to LED driver.
 * Main-task-only runtime; frozen rendering uses a copied procedural pose.
 */
#include "animation_config.h"
#if HC_ENABLE_RED_ALERT

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "red_alert.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define RA_FRAME_US       33333U
#define RA_SMOOTH_US      500000ULL
#define RA_Q16            65536U
#define RA_MAX_LEVEL      34U
#define RA_MAX_ELAPSED_US ((uint64_t)INT64_MAX / 16U)
/* One complete expansion/contraction at nominal speed. */
#define RA_CYCLE_US       2400000U
/* Radial edge width: 180 mm, doubled 0.1 mm coordinates. */
#define RA_EDGE_DX20      3600U
#define RA_MAX_SPAN       30000U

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
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == RA_MAX_LEVEL+1U,
               "Expected 35 alert levels");

static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_RED_ALERT_PRIMARY,
    .name = "Alert Speed", .units = "", .minimum = 0, .maximum = RA_MAX_LEVEL,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
} ra_pose_t;
_Static_assert(sizeof(ra_pose_t) == 8U, "Unexpected Red Alert pose layout");
_Static_assert(sizeof(ra_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Red Alert pose exceeds engine snapshot capacity");

typedef struct {
    bool active;
    bool prepared;
    uint32_t target;
    uint32_t start_rate;
    uint64_t origin_us;
    uint64_t base_clock_us;
    uint64_t last_elapsed_us;
    ra_pose_t pose;
} ra_runtime_t;
static ra_runtime_t s_runtime;

static uint32_t interpolate(uint32_t a, uint32_t b, uint64_t dt)
{
    if (dt >= RA_SMOOTH_US) return b;
    return (uint32_t)(((uint64_t)a*(RA_SMOOTH_US-dt) +
                       (uint64_t)b*dt + RA_SMOOTH_US/2U)/RA_SMOOTH_US);
}

/* Integrate the linear speed ramp from its fixed origin. No per-frame
 * accumulation, so skipped frames cannot cause motion drift. */
static uint64_t integrated_us(uint64_t dt)
{
    const uint64_t ramp = dt < RA_SMOOTH_US ? dt : RA_SMOOTH_US;
    const uint32_t target = s_rates[s_runtime.target];
    const int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    const int64_t area = (int64_t)s_runtime.start_rate*(int64_t)ramp +
        diff*(int64_t)ramp*(int64_t)ramp/(int64_t)(2U*RA_SMOOTH_US);
    const uint64_t rest = dt-ramp;
    return (uint64_t)area/RA_Q16 + (rest/RA_Q16)*target +
           ((rest%RA_Q16)*target)/RA_Q16;
}

static uint32_t time_phase(uint64_t t, uint32_t period)
{
    return (uint32_t)(((t%period)*RA_Q16)/period);
}

/* Geometry is immutable. Cache only the center and outer radius, not pixels.
 * Doubled x10/y10 coordinates preserve half-unit bounding-box centers. */
static bool s_geometry_ready;
static uint32_t s_center_x2, s_center_y2, s_max_radius;

static uint32_t distance_squared(hc_led_geometry_point_t p)
{
    const int32_t dx = (int32_t)p.x10 * 2 - (int32_t)s_center_x2;
    const int32_t dy = (int32_t)p.y10 * 2 - (int32_t)s_center_y2;
    /* Geometry initialization bounds both absolute differences to 30000. */
    return (uint32_t)(dx*dx) + (uint32_t)(dy*dy);
}

static esp_err_t initialize_geometry(void)
{
    if (s_geometry_ready) return ESP_OK;
    uint32_t min_x = UINT16_MAX, min_y = UINT16_MAX, max_x = 0, max_y = 0;
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err = hc_led_geometry_get_position(i, &p);
        if (err != ESP_OK) return err;
        if (p.x10 < min_x) min_x = p.x10;
        if (p.x10 > max_x) max_x = p.x10;
        if (p.y10 < min_y) min_y = p.y10;
        if (p.y10 > max_y) max_y = p.y10;
    }
    if (max_x-min_x > RA_MAX_SPAN || max_y-min_y > RA_MAX_SPAN ||
        max_x == min_x || max_y == min_y) return ESP_ERR_INVALID_STATE;
    s_center_x2 = min_x+max_x;
    s_center_y2 = min_y+max_y;
    uint32_t max_d2 = 0;
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err = hc_led_geometry_get_position(i, &p);
        if (err != ESP_OK) return err;
        const uint32_t d2 = distance_squared(p);
        if (d2 > max_d2) max_d2 = d2;
    }
    /* Ceil(sqrt(max_d2)), once at initialization, bounded integer search. */
    uint32_t lo = 0, hi = 2U*RA_MAX_SPAN;
    while (lo < hi) {
        const uint32_t mid = lo + (hi-lo)/2U;
        if (mid*mid < max_d2) lo = mid+1U;
        else hi = mid;
    }
    s_max_radius = lo;
    s_geometry_ready = true;
    return ESP_OK;
}

/* Cubic smoothstep in 8-bit intensity, rounded. */
static uint32_t smooth_u8(uint32_t u)
{
    return (u*u*(765U-2U*u)+32512U)/65025U;
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const ra_pose_t *pose)
{
    if (!s_geometry_ready) return ESP_ERR_INVALID_STATE;
    const uint32_t phase = time_phase(pose->clock_us, RA_CYCLE_US);
    /* 0 -> 65536 -> 0; radius advances and retreats symmetrically. */
    const uint32_t triangle = phase <= 32768U ? 2U*phase : 2U*(65536U-phase);
    /* At peak, even the most distant real pixel is inside the full-red core. */
    const uint32_t outer = (uint32_t)(((uint64_t)(s_max_radius+RA_EDGE_DX20)*triangle)/RA_Q16);
    const uint32_t inner = outer > RA_EDGE_DX20 ? outer-RA_EDGE_DX20 : 0U;
    const uint32_t outer2 = outer*outer;
    const uint32_t inner2 = inner*inner;
    /* Fast rise/fall near the beginning/end, full saturation in mid-cycle. */
    const uint32_t envelope_in = triangle >= RA_Q16/2U ? 255U : triangle*510U/RA_Q16;
    const uint32_t envelope = smooth_u8(envelope_in);
    if (envelope == 0U) {
        memset(grb, 0, count*HC_LED_COLOR_BYTES_PER_PIXEL);
        return ESP_OK;
    }
    for (size_t i = 0; i < count; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err = hc_led_geometry_get_position(i, &p);
        if (err != ESP_OK) return err;
        const uint32_t d2 = distance_squared(p);
        uint32_t r = 0;
        if (d2 <= inner2) {
            r = envelope;
        } else if (d2 < outer2) {
            /* Scale both squared-distance differences before division to keep
             * intermediate arithmetic within uint32_t. Smooth radial edge. */
            const uint32_t span = outer2-inner2;
            const uint32_t delta = outer2-d2;
            const uint32_t u = span <= UINT32_MAX/255U ? delta*255U/span :
                (delta/256U)*255U/((span+255U)/256U);
            r = (smooth_u8(u)*envelope+127U)/255U;
        }
        uint8_t *out = grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0] = 0U;
        out[1] = (uint8_t)r;
        out[2] = 0U;
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value >= 0 && value <= (int32_t)RA_MAX_LEVEL && elapsed_us >= 0 &&
           (uint64_t)elapsed_us <= RA_MAX_ELAPSED_US;
}

static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value, elapsed_us)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = initialize_geometry();
    if (err != ESP_OK) return err;
    const uint32_t pos = (uint32_t)primary_value;
    s_runtime = (ra_runtime_t){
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
    const ra_pose_t pose = {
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
    if (!out_snapshot || snapshot_size != sizeof(ra_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(ra_pose_t));
    return ESP_OK;
}

static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size != sizeof(ra_pose_t)) return ESP_ERR_INVALID_ARG;
    ra_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}

const hc_animation_descriptor_t hc_animation_red_alert = {
    .id = HC_ANIMATION_RED_ALERT,
    .name = "Red Alert",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_RED_ALERT_PRIMARY,
    .frame_interval_us = RA_FRAME_US,
    .render = render,
    .snapshot_size = sizeof(ra_pose_t),
    .activate = activate,
    .capture = capture,
    .render_frozen = render_frozen,
};
#endif /* HC_ENABLE_RED_ALERT */
