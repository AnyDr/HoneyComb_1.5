/* Eclipse v1.0 -- HoneyComb Animation Collection.
 * Two moving dark silhouettes, warm and cool coronas, overlapping shadows.
 * Logical GRB output. No allocations or additional framebuffer.
 * Main-task-only; virtual clock is the entire frozen procedural pose.
 */
#include "animation_config.h"
#if HC_ENABLE_ECLIPSE

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "eclipse.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define EC_FRAME_US       33333U
#define EC_SMOOTH_US      500000ULL
#define EC_Q16            65536U
#define EC_MAX_LEVEL      34U
#define EC_MAX_ELAPSED_US ((uint64_t)INT64_MAX / 16U)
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
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == EC_MAX_LEVEL+1U,
               "Expected 35 alert levels");

static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_ECLIPSE_PRIMARY,
    .name = "Transit Speed", .units = "", .minimum = 0, .maximum = EC_MAX_LEVEL,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
} ec_pose_t;
_Static_assert(sizeof(ec_pose_t) == 8U, "Unexpected Eclipse pose layout");
_Static_assert(sizeof(ec_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Eclipse pose exceeds engine snapshot capacity");

typedef struct {
    bool active;
    bool prepared;
    uint32_t target;
    uint32_t start_rate;
    uint64_t origin_us;
    uint64_t base_clock_us;
    uint64_t last_elapsed_us;
    ec_pose_t pose;
} ec_runtime_t;
static ec_runtime_t s_runtime;

static uint32_t interpolate(uint32_t a, uint32_t b, uint64_t dt)
{
    if (dt >= EC_SMOOTH_US) return b;
    return (uint32_t)(((uint64_t)a*(EC_SMOOTH_US-dt) +
                       (uint64_t)b*dt + EC_SMOOTH_US/2U)/EC_SMOOTH_US);
}

/* Integrate the linear speed ramp from its fixed origin. No per-frame
 * accumulation, so skipped frames cannot cause motion drift. */
static uint64_t integrated_us(uint64_t dt)
{
    const uint64_t ramp = dt < EC_SMOOTH_US ? dt : EC_SMOOTH_US;
    const uint32_t target = s_rates[s_runtime.target];
    const int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    const int64_t area = (int64_t)s_runtime.start_rate*(int64_t)ramp +
        diff*(int64_t)ramp*(int64_t)ramp/(int64_t)(2U*EC_SMOOTH_US);
    const uint64_t rest = dt-ramp;
    return (uint64_t)area/EC_Q16 + (rest/EC_Q16)*target +
           ((rest%EC_Q16)*target)/EC_Q16;
}

/* Coordinates are rounded to millimetres. Immutable geometry bounds only. */
static bool s_geometry_ready;
static uint32_t s_min_x, s_min_y, s_width, s_height;

static esp_err_t initialize_geometry(void)
{
    if (s_geometry_ready) return ESP_OK;
    uint32_t min_x = UINT16_MAX, min_y = UINT16_MAX, max_x = 0, max_y = 0;
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err = hc_led_geometry_get_position(i, &p);
        if (err != ESP_OK) return err;
        uint32_t x = ((uint32_t)p.x10+5U)/10U;
        uint32_t y = ((uint32_t)p.y10+5U)/10U;
        if (x < min_x) min_x = x;
        if (x > max_x) max_x = x;
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
    }
    if (max_x == min_x || max_y == min_y || max_x-min_x > 3000U ||
        max_y-min_y > 3000U) return ESP_ERR_INVALID_STATE;
    s_min_x = min_x; s_min_y = min_y;
    s_width = max_x-min_x; s_height = max_y-min_y;
    s_geometry_ready = true;
    return ESP_OK;
}

/* Quarter-wave sine table, Q12. Interpolation is done once per pose field. */
static const int16_t s_sine[] = {0, 201, 401, 601, 799, 995, 1189, 1380, 1567, 1751, 1931, 2106, 2276, 2440, 2598, 2751, 2896, 3035, 3166, 3290, 3406, 3513, 3612, 3703, 3784, 3857, 3920, 3973, 4017, 4052, 4076, 4091, 4096};
static int32_t sin_q12(uint32_t phase)
{
    uint32_t quadrant = (phase & 65535U) >> 14;
    uint32_t p = phase & 16383U;
    if (quadrant & 1U) p = 16384U-p;
    uint32_t i = p >> 9, f = p & 511U;
    int32_t v = s_sine[i];
    if (i < 32U) v += ((s_sine[i+1U]-v)*(int32_t)f+256)/512;
    return quadrant >= 2U ? -v : v;
}
static int32_t osc(uint64_t t, uint32_t period, uint32_t phase)
{
    return sin_q12((uint32_t)((t%period)*65536ULL/period)+phase);
}
static uint32_t smooth_u8(uint32_t u)
{
    return (u*u*(765U-2U*u)+32512U)/65025U;
}
static uint32_t scale_u8(uint32_t a, uint32_t b) { return (a*b+127U)/255U; }
static uint8_t sat_u8(uint32_t x) { return (uint8_t)(x>255U?255U:x); }
static uint32_t abs32(int32_t x) { return (uint32_t)(x<0?-x:x); }
static uint32_t sq(uint32_t x) { return x*x; }

/* Rising smoothstep between two squared radii. All radii are <= 700 mm. */
static uint32_t radial_rise(uint32_t d2, uint32_t a2, uint32_t b2)
{
    if (d2 <= a2) return 0;
    if (d2 >= b2) return 255U;
    return smooth_u8((d2-a2)*255U/(b2-a2));
}

typedef struct {
    int32_t x, y;
    uint32_t dark2, rim2, ring2, halo2;
    uint32_t r, g, b;
    uint32_t ray_phase;
} disk_t;

static disk_t make_disk(int32_t x, int32_t y, uint32_t radius,
                        uint32_t r, uint32_t g, uint32_t b, uint32_t phase)
{
    return (disk_t){ .x=x, .y=y, .dark2=sq(radius-24U),
        .rim2=sq(radius+18U), .ring2=sq(radius+100U),
        .halo2=sq(radius+260U), .r=r, .g=g, .b=b, .ray_phase=phase };
}

/* Bright thin corona plus broader anisotropic glow. The radial boundary
 * remains circular; only the outer glow is modulated by axial/diagonal rays. */
static void disk_field(const disk_t *d, int32_t x, int32_t y,
                       uint32_t *mask, uint32_t *r, uint32_t *g, uint32_t *b)
{
    uint32_t dx=abs32(x-d->x), dy=abs32(y-d->y), d2=sq(dx)+sq(dy);
    uint32_t visible=radial_rise(d2,d->dark2,d->rim2);
    *mask=scale_u8(*mask,visible);
    if (d2<=d->dark2 || d2>=d->halo2) return;
    uint32_t rim=scale_u8(visible,255U-radial_rise(d2,d->rim2,d->ring2));
    uint32_t halo=scale_u8(visible,255U-radial_rise(d2,d->rim2,d->halo2));
    uint32_t hi=dx>dy?dx:dy, lo=dx>dy?dy:dx;
    uint32_t ratio=hi?lo*255U/hi:0U;
    /* Eight rays: axes and diagonals, with slowly changing balance. */
    uint32_t axial=255U-smooth_u8(ratio);
    uint32_t diagonal=smooth_u8(ratio);
    uint32_t rays=scale_u8(scale_u8(axial,axial),d->ray_phase)+
                  scale_u8(scale_u8(diagonal,diagonal),255U-d->ray_phase);
    uint32_t glow=scale_u8(halo,35U+scale_u8(rays,100U));
    uint32_t strength=rim+glow;
    if (strength>255U) strength=255U;
    /* The mask is applied to background separately: do not square the
     * current disk's edge profile, but occult this corona by the other disk. */
    *r=scale_u8(d->r,strength);
    *g=scale_u8(d->g,strength);
    *b=scale_u8(d->b,strength);
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const ec_pose_t *pose)
{
    if (!s_geometry_ready) return ESP_ERR_INVALID_STATE;
    uint64_t t=pose->clock_us;
    int32_t cx=(int32_t)(s_width/2U), cy=(int32_t)(s_height/2U);
    uint32_t breathing=(uint32_t)(osc(t,17000000U,0)+4096);
    disk_t main=make_disk(cx+osc(t,21000000U,0)*(int32_t)(s_width*34U/100U)/4096,
                          cy+osc(t,29000000U,5000U)*(int32_t)(s_height*18U/100U)/4096,
                          305U+breathing*36U/8192U,255U,190U,90U,
                          (uint32_t)(osc(t,13000000U,0)+4096)*255U/8192U);
    disk_t moon=make_disk(cx+osc(t,27000000U,28000U)*(int32_t)(s_width*40U/100U)/4096,
                          cy+osc(t,19000000U,44000U)*(int32_t)(s_height*27U/100U)/4096,
                          168U+(uint32_t)(osc(t,23000000U,12000U)+4096)*32U/8192U,
                          100U,185U,255U,
                          (uint32_t)(osc(t,11000000U,17000U)+4096)*255U/8192U);
    for (size_t i=0; i<count; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        int32_t x=(int32_t)(((uint32_t)p.x10+5U)/10U)-(int32_t)s_min_x;
        int32_t y=(int32_t)(((uint32_t)p.y10+5U)/10U)-(int32_t)s_min_y;
        uint32_t mix=(uint32_t)x*255U/s_width;
        /* Broad warm/cool luminous field; dark holes travel through it. */
        uint32_t base_r=54U-scale_u8(mix,31U)+breathing*9U/8192U;
        uint32_t base_g=12U+scale_u8(mix,7U);
        uint32_t base_b=17U+scale_u8(mix,39U);
        uint32_t m1=255U,m2=255U,r1=0,g1=0,b1=0,r2=0,g2=0,b2=0;
        disk_field(&main,x,y,&m1,&r1,&g1,&b1);
        disk_field(&moon,x,y,&m2,&r2,&g2,&b2);
        uint32_t mask=scale_u8(m1,m2);
        /* Both silhouettes are genuinely dark, even where coronas overlap. */
        uint8_t *out=grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0]=sat_u8(scale_u8(base_g,mask)+scale_u8(g1,m2)+scale_u8(g2,m1));
        out[1]=sat_u8(scale_u8(base_r,mask)+scale_u8(r1,m2)+scale_u8(r2,m1));
        out[2]=sat_u8(scale_u8(base_b,mask)+scale_u8(b1,m2)+scale_u8(b2,m1));
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value >= 0 && value <= (int32_t)EC_MAX_LEVEL && elapsed_us >= 0 &&
           (uint64_t)elapsed_us <= EC_MAX_ELAPSED_US;
}

static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value, elapsed_us)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = initialize_geometry();
    if (err != ESP_OK) return err;
    const uint32_t pos = (uint32_t)primary_value;
    s_runtime = (ec_runtime_t){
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
    const ec_pose_t pose = {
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
    if (!out_snapshot || snapshot_size != sizeof(ec_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(ec_pose_t));
    return ESP_OK;
}

static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size != sizeof(ec_pose_t)) return ESP_ERR_INVALID_ARG;
    ec_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}

const hc_animation_descriptor_t hc_animation_eclipse = {
    .id = HC_ANIMATION_ECLIPSE,
    .name = "Eclipse",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_ECLIPSE_PRIMARY,
    .frame_interval_us = EC_FRAME_US,
    .render = render,
    .snapshot_size = sizeof(ec_pose_t),
    .activate = activate,
    .capture = capture,
    .render_frozen = render_frozen,
};
#endif /* HC_ENABLE_ECLIPSE */
