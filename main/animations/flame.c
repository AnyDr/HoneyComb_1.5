/* Flame v1.0 -- HoneyComb Animation Collection.
 * Advected multiscale noise, rising tongues, hot cores and drifting embers.
 * Physical XY: +Y is up. Integer-only normalized GRB; no extra framebuffer.
 * Main-task-only runtime; frozen pose stores virtual time and smoothed fury.
 */
#include "animation_config.h"
#if HC_ENABLE_FLAME

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "flame.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define FL_FRAME_US          33333U
#define FL_SMOOTH_US         500000ULL
#define FL_Q16               65536U
#define FL_MAX_ACTIVITY      34U
#define FL_MAX_ELAPSED_US    ((uint64_t)INT64_MAX / 16U)
#define FL_X_MIN10           0U
#define FL_X_MAX10           17670U
#define FL_Y_MIN10           55U
#define FL_Y_MAX10           8782U
/* All distances below are in 0.1 mm. Tune independently of global brightness. */
#define FL_HEIGHT_MIN10      1900U
#define FL_HEIGHT_MAX10      8400U
#define FL_EDGE10            1050U
#define FL_SPARK_COUNT       5U
#define FL_SPARK_RADIUS_X10  190U
#define FL_SPARK_RADIUS_Y10  370U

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
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == FL_MAX_ACTIVITY+1U,
               "Expected 35 activity rates");

static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_FLAME_PRIMARY,
    .name = "Fury", .units = "", .minimum = 0, .maximum = FL_MAX_ACTIVITY,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
    uint32_t fury_q16;
    uint32_t reserved;
} fl_pose_t;
_Static_assert(sizeof(fl_pose_t) == 16U, "Unexpected Flame pose layout");
_Static_assert(sizeof(fl_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Flame pose exceeds engine snapshot capacity");

typedef struct {
    bool active;
    bool prepared;
    uint32_t target;
    uint32_t start_rate;
    uint32_t start_fury;
    uint64_t origin_us;
    uint64_t base_clock_us;
    uint64_t last_elapsed_us;
    fl_pose_t pose;
} fl_runtime_t;
static fl_runtime_t s_runtime;

static uint32_t fury_target(uint32_t pos)
{
    return (pos * FL_Q16 + FL_MAX_ACTIVITY/2U) / FL_MAX_ACTIVITY;
}

static uint32_t fury_at(uint64_t dt)
{
    uint32_t target = fury_target(s_runtime.target);
    if (dt >= FL_SMOOTH_US) return target;
    return (uint32_t)(((uint64_t)s_runtime.start_fury * (FL_SMOOTH_US-dt) +
                      (uint64_t)target * dt + FL_SMOOTH_US/2U) / FL_SMOOTH_US);
}

static uint32_t rate_at(uint64_t dt)
{
    uint32_t target = s_rates[s_runtime.target];
    if (dt >= FL_SMOOTH_US) return target;
    return (uint32_t)(((uint64_t)s_runtime.start_rate * (FL_SMOOTH_US-dt) +
                       (uint64_t)target * dt + FL_SMOOTH_US/2U) / FL_SMOOTH_US);
}

/* Integrate from a fixed ramp origin, independent of delivered frame count.
 * The elapsed bound and rate table keep all intermediate products in range. */
static uint64_t integrated_us(uint64_t dt)
{
    uint64_t ramp = dt < FL_SMOOTH_US ? dt : FL_SMOOTH_US;
    uint32_t target = s_rates[s_runtime.target];
    int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    int64_t area = (int64_t)s_runtime.start_rate * (int64_t)ramp +
        diff * (int64_t)ramp * (int64_t)ramp / (int64_t)(2U*FL_SMOOTH_US);
    uint64_t rest = dt - ramp;
    return (uint64_t)area / FL_Q16 + (rest / FL_Q16)*target +
           ((rest % FL_Q16)*target)/FL_Q16;
}

/* Smooth, deterministic value noise. Q24.8 lattice coordinates wrap modulo
 * 2^32, including the neighbor of the final lattice cell. No frame-based RNG. */
static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= UINT32_C(0x7feb352d);
    x ^= x >> 15;
    x *= UINT32_C(0x846ca68b);
    return x ^ (x >> 16);
}

static uint32_t lattice(uint32_t x, uint32_t y, uint32_t seed)
{
    return hash32(x * UINT32_C(0x9e3779b1) ^
                  y * UINT32_C(0x85ebca77) ^ seed) >> 24;
}

static uint32_t smooth_u8(uint32_t x)
{
    return (x*x*(765U-2U*x)+32512U)/65025U;
}

static uint32_t mix_u8(uint32_t a, uint32_t b, uint32_t t)
{
    return (a*(255U-t)+b*t+127U)/255U;
}

static uint32_t noise(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t ix=x>>8, iy=y>>8;
    uint32_t nx=(ix+1U)&UINT32_C(0x00ffffff);
    uint32_t ny=(iy+1U)&UINT32_C(0x00ffffff);
    uint32_t fx=smooth_u8(x&255U), fy=smooth_u8(y&255U);
    uint32_t a=mix_u8(lattice(ix,iy,seed),lattice(nx,iy,seed),fx);
    uint32_t b=mix_u8(lattice(ix,ny,seed),lattice(nx,ny,seed),fx);
    return mix_u8(a,b,fy);
}

static uint32_t mix_q16(uint32_t a, uint32_t b, uint32_t f)
{
    return (uint32_t)(((uint64_t)a*(FL_Q16-f)+(uint64_t)b*f+FL_Q16/2U)/FL_Q16);
}

static uint32_t abs_i32(int32_t v)
{
    return (uint32_t)(v<0?-v:v);
}

static uint8_t sat_u8(uint32_t v)
{
    return (uint8_t)(v>255U?255U:v);
}

/* Black -> deep red -> orange -> gold -> hot pale gold. RGB, not GRB.
 * 17 knots at heat 0,16,...,256. All are normalized before global scaling. */
static const uint8_t s_palette[17][3] = {
    {0,0,0}, {8,0,0}, {28,0,0}, {58,1,0}, {100,2,0},
    {149,6,0}, {195,13,0}, {232,25,0}, {255,40,0},
    {255,62,1}, {255,85,2}, {255,111,5}, {255,140,12},
    {255,172,26}, {255,204,53}, {255,231,96}, {255,248,172},
};

static void heat_rgb(uint32_t heat, uint32_t *r, uint32_t *g, uint32_t *b)
{
    uint32_t i=heat>>4, f=heat&15U;
    const uint8_t *a=s_palette[i], *z=s_palette[i+1U];
    *r=(a[0]*(16U-f)+z[0]*f+8U)>>4;
    *g=(a[1]*(16U-f)+z[1]*f+8U)>>4;
    *b=(a[2]*(16U-f)+z[2]*f+8U)>>4;
}

typedef struct {
    int32_t x, y;
    uint32_t gain;
} fl_spark_t;

/* Each lane schedules independent embers from absolute virtual time. A spark
 * is born and dies at zero gain. Fury fades in additional lanes rather than
 * resetting spark trajectories. All positions are in 0.1 mm. */
static size_t prepare_sparks(const fl_pose_t *pose, fl_spark_t *out)
{
    size_t n=0;
    for (uint32_t j=0;j<FL_SPARK_COUNT;++j) {
        uint32_t period=UINT32_C(5100000)+j*UINT32_C(930000);
        uint64_t shifted=pose->clock_us+(uint64_t)j*UINT32_C(1700000);
        uint32_t event=(uint32_t)(shifted/period);
        uint32_t age=(uint32_t)(shifted%period);
        uint32_t h=hash32(event ^ (UINT32_C(0xa511e9b3)*(j+1U)));
        uint32_t life=UINT32_C(1350000)+(h%UINT32_C(850000));
        if (age>=life) continue;
        uint32_t level=pose->fury_q16;
        uint32_t threshold=j*FL_Q16/FL_SPARK_COUNT;
        if (j!=0U && level<=threshold) continue;
        uint32_t visibility=j==0U?255U:(level-threshold)*255U/(FL_Q16/FL_SPARK_COUNT);
        if (visibility>255U) visibility=255U;
        uint32_t u=age*255U/life;
        uint32_t fade=smooth_u8(u<52U?u*255U/52U:
                               u>154U?(255U-u)*255U/101U:255U);
        uint32_t gain=fade*visibility/255U;
        if (!gain) continue;
        uint32_t seed=hash32(h ^ UINT32_C(0xc2b2ae35));
        int32_t x0=(int32_t)(700U+seed%(FL_X_MAX10-1400U));
        int32_t drift=(int32_t)((seed>>16)%1801U)-900;
        int32_t y0=(int32_t)(1100U+(h>>16)%2001U);
        uint32_t rise=3700U+seed%3001U;
        out[n++]=(fl_spark_t){
            .x=x0+drift*(int32_t)u/255,
            .y=y0+(int32_t)(rise*u/255U),
            .gain=gain,
        };
    }
    return n;
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const fl_pose_t *pose)
{
    uint32_t fury=pose->fury_q16;
    if (fury>FL_Q16 || pose->reserved!=0U ||
        pose->clock_us>FL_MAX_ELAPSED_US*3U) return ESP_ERR_INVALID_ARG;
    uint32_t height_base=mix_q16(FL_HEIGHT_MIN10,FL_HEIGHT_MAX10,fury);
    uint32_t height_var=mix_q16(1450U,3100U,fury);
    uint32_t cooling=mix_q16(206U,177U,fury);
    uint32_t base_loss=mix_q16(88U,24U,fury);
    uint32_t time_slow=(uint32_t)(pose->clock_us/UINT64_C(11500));
    uint32_t time_up=(uint32_t)(pose->clock_us/UINT64_C(2600));
    uint32_t time_detail=(uint32_t)(pose->clock_us/UINT64_C(1550));
    fl_spark_t sparks[FL_SPARK_COUNT];
    size_t spark_count=prepare_sparks(pose,sparks);

    for (size_t i=0;i<count;++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        uint32_t x=p.x10;
        uint32_t y=p.y10>FL_Y_MIN10?(uint32_t)p.y10-FL_Y_MIN10:0U;
        /* Broad source patches and lateral curling of the rising tongues.
         * Moving the sampling coordinate downward makes heat travel upward. */
        uint32_t source=noise(x*256U/3600U,time_slow,UINT32_C(0x523a19ef));
        uint32_t flow=noise(x*256U/2800U,y*256U/3000U-time_up,UINT32_C(0x2d97c713));
        int32_t bend=((int32_t)flow-128)*(int32_t)(400U+y/4U)/128;
        uint32_t wx=(uint32_t)((int32_t)x+4096+bend);
        uint32_t tongue=noise(wx*256U/2400U,y*256U/2400U-time_up,UINT32_C(0xe4c86b17));
        int32_t height=(int32_t)height_base+
            ((int32_t)source-128)*(int32_t)height_var/128+
            ((int32_t)tongue-128)*(int32_t)height_var/192;
        if (height<450) height=450;
        uint32_t r=0,g=0,b=0;
        if (y<(uint32_t)height) {
            uint32_t detail=noise(wx*256U/1150U,y*256U/1250U-time_detail,
                                  UINT32_C(0x194ebad5));
            uint32_t altitude=y*256U/(uint32_t)height;
            /* Hot, textured roots; cooler edges and tips, with rising filaments. */
            int32_t heat=247-(int32_t)(altitude*cooling/256U)
                         -(int32_t)((255U-source)*base_loss/255U)
                         +((int32_t)tongue-128)*62/128
                         +((int32_t)detail-128)*35/128;
            if (heat<0) heat=0;
            if (heat>255) heat=255;
            uint32_t edge=(uint32_t)height-y;
            uint32_t envelope=edge>=FL_EDGE10?255U:smooth_u8(edge*255U/FL_EDGE10);
            heat_rgb((uint32_t)heat,&r,&g,&b);
            r=r*envelope/255U; g=g*envelope/255U; b=b*envelope/255U;
        }
        /* Soft, warm rising sparks overlay the fire, not an independent strobe. */
        for (size_t j=0;j<spark_count;++j) {
            uint32_t dx=abs_i32((int32_t)x-sparks[j].x);
            uint32_t dy=abs_i32((int32_t)y-sparks[j].y);
            if (dx>=FL_SPARK_RADIUS_X10 || dy>=FL_SPARK_RADIUS_Y10) continue;
            uint32_t ux=dx*255U/FL_SPARK_RADIUS_X10;
            uint32_t uy=dy*255U/FL_SPARK_RADIUS_Y10;
            uint32_t d2=ux*ux+uy*uy;
            if (d2>=65025U) continue;
            uint32_t k=smooth_u8(255U-d2*255U/65025U)*sparks[j].gain/255U;
            r+=k; g+=k*170U/255U; b+=k*38U/255U;
        }
        uint8_t *out=grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0]=sat_u8(g); out[1]=sat_u8(r); out[2]=sat_u8(b);
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value >= 0 && value <= (int32_t)FL_MAX_ACTIVITY && elapsed_us >= 0 &&
           (uint64_t)elapsed_us <= FL_MAX_ELAPSED_US;
}

static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value,elapsed_us)) return ESP_ERR_INVALID_ARG;
    uint32_t pos = (uint32_t)primary_value;
    s_runtime = (fl_runtime_t){
        .active = true, .target = pos, .start_rate = s_rates[pos],
        .start_fury = fury_target(pos),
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
    fl_pose_t pose = {
        .clock_us = s_runtime.base_clock_us + integrated_us(dt),
        .fury_q16 = fury_at(dt), .reserved = 0U,
    };
    esp_err_t err = render_pose(grb,pixel_count,&pose);
    if (err != ESP_OK) return err;
    /* Retarget only after successful preparation. Current position is unchanged
     * at the command instant, including when a ramp is already in progress. */
    uint32_t target = (uint32_t)parameter_values[0];
    if (target != s_runtime.target) {
        s_runtime.start_rate = rate_at(dt);
        s_runtime.start_fury = pose.fury_q16;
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
    if (!out_snapshot || snapshot_size != sizeof(fl_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(fl_pose_t));
    return ESP_OK;
}

static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size != sizeof(fl_pose_t)) return ESP_ERR_INVALID_ARG;
    fl_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}

const hc_animation_descriptor_t hc_animation_flame = {
    .id = HC_ANIMATION_FLAME,
    .name = "Flame",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_FLAME_PRIMARY,
    .frame_interval_us = FL_FRAME_US,
    .render = render,
    .snapshot_size = sizeof(fl_pose_t),
    .activate = activate,
    .capture = capture,
    .render_frozen = render_frozen,
};
#endif /* HC_ENABLE_FLAME */
