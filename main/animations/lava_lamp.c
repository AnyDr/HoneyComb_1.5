/* Lava Lamp v1.0 -- HoneyComb Animation Collection.
 * Five moving XY metaballs. Integer-only rendering, normalized GRB.
 * Main-task-only runtime; frozen pose contains only virtual time (us). */
#include "animation_config.h"
#if HC_ENABLE_LAVA_LAMP

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "lava_lamp.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define LL_FRAME_US          33333U
#define LL_SMOOTH_US         500000ULL
#define LL_Q16               65536U
#define LL_FIELD_ONE         4096U
#define LL_MAX_ACTIVITY      34U
#define LL_BODY_COUNT        5U
#define LL_MAX_ELAPSED_US    ((uint64_t)INT64_MAX / 16U)
/* Field threshold and brightness slope in Q12: 0.22 and 1.30. */
#define LL_THRESHOLD         901U
#define LL_SLOPE_Q12         5325U
#define LL_BG_R              8U
#define LL_BG_G              2U
#define LL_BG_B              20U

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
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == LL_MAX_ACTIVITY+1U,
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

/* q = squared distance / squared radius, sampled every 1/64.
 * Smooth metaball kernel (1/(1+2*q*q) - 1/33)/(1-1/33), truncated
 * at q=4. The table avoids division in the pixel/body inner loop. */
static const uint16_t s_field[257] = {
    4096U, 4094U, 4088U, 4078U, 4063U, 4045U, 4023U, 3997U, 3968U, 3935U, 3899U, 3860U,
    3819U, 3774U, 3727U, 3678U, 3627U, 3574U, 3519U, 3463U, 3406U, 3348U, 3289U, 3229U,
    3169U, 3108U, 3048U, 2987U, 2927U, 2866U, 2806U, 2747U, 2688U, 2630U, 2572U, 2515U,
    2459U, 2404U, 2349U, 2296U, 2243U, 2192U, 2141U, 2092U, 2043U, 1996U, 1950U, 1904U,
    1860U, 1816U, 1774U, 1733U, 1692U, 1653U, 1615U, 1577U, 1541U, 1505U, 1470U, 1437U,
    1404U, 1372U, 1340U, 1310U, 1280U, 1251U, 1223U, 1195U, 1169U, 1142U, 1117U, 1092U,
    1068U, 1045U, 1022U, 999U, 978U, 956U, 936U, 916U, 896U, 877U, 858U, 840U,
    822U, 805U, 788U, 772U, 755U, 740U, 724U, 710U, 695U, 681U, 667U, 653U,
    640U, 627U, 614U, 602U, 590U, 578U, 567U, 555U, 544U, 534U, 523U, 513U,
    503U, 493U, 483U, 474U, 465U, 456U, 447U, 438U, 430U, 422U, 414U, 406U,
    398U, 390U, 383U, 376U, 368U, 361U, 355U, 348U, 341U, 335U, 329U, 322U,
    316U, 310U, 304U, 299U, 293U, 288U, 282U, 277U, 272U, 266U, 261U, 257U,
    252U, 247U, 242U, 238U, 233U, 229U, 224U, 220U, 216U, 212U, 208U, 204U,
    200U, 196U, 192U, 189U, 185U, 181U, 178U, 174U, 171U, 168U, 164U, 161U,
    158U, 155U, 152U, 148U, 145U, 143U, 140U, 137U, 134U, 131U, 128U, 126U,
    123U, 121U, 118U, 115U, 113U, 110U, 108U, 106U, 103U, 101U, 99U, 97U,
    94U, 92U, 90U, 88U, 86U, 84U, 82U, 80U, 78U, 76U, 74U, 72U,
    70U, 68U, 66U, 65U, 63U, 61U, 59U, 58U, 56U, 54U, 53U, 51U,
    50U, 48U, 47U, 45U, 43U, 42U, 41U, 39U, 38U, 36U, 35U, 33U,
    32U, 31U, 29U, 28U, 27U, 26U, 24U, 23U, 22U, 21U, 19U, 18U,
    17U, 16U, 15U, 14U, 12U, 11U, 10U, 9U, 8U, 7U, 6U, 5U,
    4U, 3U, 2U, 1U, 0U,
};

static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_LAVA_LAMP_PRIMARY,
    .name = "Activity", .units = "", .minimum = 0, .maximum = LL_MAX_ACTIVITY,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
} ll_pose_t;
_Static_assert(sizeof(ll_pose_t) == 8U, "Unexpected Lava Lamp pose layout");
_Static_assert(sizeof(ll_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Lava Lamp pose exceeds engine snapshot capacity");

typedef struct {
    bool active;
    bool prepared;
    uint32_t target;
    uint32_t start_rate;
    uint64_t origin_us;
    uint64_t base_clock_us;
    uint64_t last_elapsed_us;
    ll_pose_t pose;
} ll_runtime_t;
static ll_runtime_t s_runtime;

/* Spatial model in mm. Periods in us; phases are unsigned Q16 turns.
 * Tune these five rows for motion, mass size and base palette. */
typedef struct {
    uint32_t px, py, pr;
    uint16_t phase_x, phase_y, phase_r;
    int16_t ax, ay, radius, breathe;
    uint8_t r, g, b;
} ll_spec_t;
static const ll_spec_t s_specs[LL_BODY_COUNT] = {
    {18000000U, 13000000U, 23000000U,     0U,  8200U, 12000U, 585, 240, 280, 38, 255,  63,  12},
    {23000000U, 19000000U, 17000000U, 13107U, 25200U,  1000U, 565, 270, 245, 34, 243,  18, 106},
    {29000000U, 21000000U, 31000000U, 26214U, 42600U, 31000U, 620, 220, 310, 42, 135,  26, 255},
    {17000000U, 16000000U, 26000000U, 39322U, 59000U, 47000U, 530, 265, 265, 36,  18, 135, 255},
    {25000000U, 24000000U, 19000000U, 52429U, 12500U, 55000U, 600, 205, 230, 32, 255, 145,  20},
};

typedef struct {
    int32_t x, y;
    uint32_t radius_sq;
    uint32_t inv_radius_q24;
    uint8_t r, g, b;
} ll_body_t;

static uint32_t rate_at(uint64_t dt)
{
    uint32_t target = s_rates[s_runtime.target];
    if (dt >= LL_SMOOTH_US) return target;
    return (uint32_t)(((uint64_t)s_runtime.start_rate * (LL_SMOOTH_US-dt) +
                       (uint64_t)target * dt + LL_SMOOTH_US/2U) / LL_SMOOTH_US);
}

/* Integrate from a fixed ramp origin, independent of delivered frame count.
 * The elapsed bound and rate table keep all intermediate products in range. */
static uint64_t integrated_us(uint64_t dt)
{
    uint64_t ramp = dt < LL_SMOOTH_US ? dt : LL_SMOOTH_US;
    uint32_t target = s_rates[s_runtime.target];
    int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    int64_t area = (int64_t)s_runtime.start_rate * (int64_t)ramp +
        diff * (int64_t)ramp * (int64_t)ramp / (int64_t)(2U*LL_SMOOTH_US);
    uint64_t rest = dt - ramp;
    return (uint64_t)area / LL_Q16 + (rest / LL_Q16)*target +
           ((rest % LL_Q16)*target)/LL_Q16;
}

static int32_t sine_at(uint64_t time_us, uint32_t period_us, uint16_t offset)
{
    uint32_t phase = (uint32_t)(((time_us % period_us)*LL_Q16)/period_us);
    phase = (phase + offset) & 0xffffU;
    uint32_t index = phase >> 8;
    int32_t fraction = (int32_t)(phase & 255U);
    int32_t a = s_sine[index], b = s_sine[(index+1U)&255U];
    return (a*(256-fraction) + b*fraction)/256;
}

static int32_t wave_mm(uint64_t t, uint32_t period, uint16_t phase, int32_t amplitude)
{
    return sine_at(t, period, phase)*amplitude/32767;
}

static void evaluate_bodies(ll_body_t bodies[LL_BODY_COUNT], uint64_t t)
{
    /* Center of the approved LED bounding box: (883.5, 441.85) mm.
     * Rounded to whole mm for bounded 32-bit pixel distance calculations. */
    for (unsigned i = 0; i < LL_BODY_COUNT; ++i) {
        const ll_spec_t *s = &s_specs[i];
        int32_t radius = s->radius + wave_mm(t,s->pr,s->phase_r,s->breathe);
        uint32_t r2 = (uint32_t)(radius*radius);
        bodies[i] = (ll_body_t){
            .x = 884 + wave_mm(t,s->px,s->phase_x,s->ax) +
                  wave_mm(t,s->py+7000000U,s->phase_r,65),
            .y = 442 + wave_mm(t,s->py,s->phase_y,s->ay) +
                  wave_mm(t,s->px+9000000U,s->phase_r,30),
            .radius_sq = r2,
            .inv_radius_q24 = ((1U<<24)+r2/2U)/r2,
            .r = s->r, .g = s->g, .b = s->b,
        };
    }
}

static uint32_t field_weight(const ll_body_t *body, int32_t x, int32_t y)
{
    int32_t dx = x-body->x, dy = y-body->y;
    uint32_t d2 = (uint32_t)(dx*dx + dy*dy);
    if (d2 >= 4U*body->radius_sq) return 0;
    /* q in Q24, index = q*64. Interpolation uses 8 fractional bits. */
    uint32_t q = d2*body->inv_radius_q24;
    uint32_t i = q >> 18;
    if (i >= 256U) return 0;
    uint32_t f = (q >> 10)&255U;
    return (s_field[i]*(256U-f) + s_field[i+1U]*f + 128U) >> 8;
}

static uint32_t brightness_level(uint32_t sum)
{
    if (sum <= LL_THRESHOLD) return 0;
    uint32_t k = ((sum-LL_THRESHOLD)*LL_SLOPE_Q12 + LL_FIELD_ONE/2U)>>12;
    if (k >= LL_FIELD_ONE) return 255U;
    /* Smoothstep k*k*(3-2*k), with Q12 intermediate rounding. */
    uint32_t square = (k*k+LL_FIELD_ONE/2U)>>12;
    uint32_t eased = (square*(3U*LL_FIELD_ONE-2U*k)+LL_FIELD_ONE/2U)>>12;
    return (eased*255U+LL_FIELD_ONE/2U)>>12;
}

static uint8_t mix_channel(uint32_t weighted, uint32_t sum,
                           uint32_t level, uint32_t background)
{
    /* weighted <= 5*4096*255. Multiplication by level fits uint32_t.
     * Blend weighted average with the dark background, rounding once. */
    uint32_t denom = sum*255U;
    uint32_t numerator = weighted*level + background*(255U-level)*sum;
    return (uint8_t)((numerator+denom/2U)/denom);
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const ll_pose_t *pose)
{
    ll_body_t bodies[LL_BODY_COUNT];
    evaluate_bodies(bodies,pose->clock_us);
    for (size_t i = 0; i < count; ++i) {
        hc_led_geometry_point_t point;
        esp_err_t err = hc_led_geometry_get_position(i,&point);
        if (err != ESP_OK) return err;
        int32_t x = ((int32_t)point.x10+5)/10;
        int32_t y = ((int32_t)point.y10+5)/10;
        uint32_t sum=0, r=0, g=0, b=0;
        for (unsigned j = 0; j < LL_BODY_COUNT; ++j) {
            uint32_t w = field_weight(&bodies[j],x,y);
            sum += w;
            r += w*bodies[j].r;
            g += w*bodies[j].g;
            b += w*bodies[j].b;
        }
        uint32_t level = brightness_level(sum);
        uint8_t *p = grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        if (!level) {
            p[0]=LL_BG_G; p[1]=LL_BG_R; p[2]=LL_BG_B;
        } else {
            p[0]=mix_channel(g,sum,level,LL_BG_G);
            p[1]=mix_channel(r,sum,level,LL_BG_R);
            p[2]=mix_channel(b,sum,level,LL_BG_B);
        }
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value >= 0 && value <= (int32_t)LL_MAX_ACTIVITY && elapsed_us >= 0 &&
           (uint64_t)elapsed_us <= LL_MAX_ELAPSED_US;
}

static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value,elapsed_us)) return ESP_ERR_INVALID_ARG;
    uint32_t pos = (uint32_t)primary_value;
    s_runtime = (ll_runtime_t){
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
    ll_pose_t pose = { .clock_us = s_runtime.base_clock_us + integrated_us(dt) };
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
    if (!out_snapshot || snapshot_size != sizeof(ll_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(ll_pose_t));
    return ESP_OK;
}

static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size != sizeof(ll_pose_t)) return ESP_ERR_INVALID_ARG;
    ll_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}

const hc_animation_descriptor_t hc_animation_lava_lamp = {
    .id = HC_ANIMATION_LAVA_LAMP,
    .name = "Lava Lamp",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_LAVA_LAMP_PRIMARY,
    .frame_interval_us = LL_FRAME_US,
    .render = render,
    .snapshot_size = sizeof(ll_pose_t),
    .activate = activate,
    .capture = capture,
    .render_frozen = render_frozen,
};
#endif /* HC_ENABLE_LAVA_LAMP */
