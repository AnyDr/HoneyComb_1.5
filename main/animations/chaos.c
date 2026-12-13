/* Chaos v1.0 -- HoneyComb Animation Collection.
 * Counter-rotating spiral streams, inward travel, glowing vortex core.
 * All geometry in 0.1 mm; normalized GRB output, main-task-only lifecycle.
 * No allocations, hardware calls, extra framebuffer or floating point.
 */
#include "animation_config.h"
#if HC_ENABLE_CHAOS
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "chaos.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define CH_FRAME_US 33333U
#define CH_SMOOTH_US 500000ULL
#define CH_Q16 65536U
#define CH_MAX_ACTIVITY 34U
#define CH_MAX_ELAPSED_US ((uint64_t)INT64_MAX / 16U)
/* Actual LED bounds from the approved geometry audit (0.1 mm). */
#define CH_CENTER_X10 8835
#define CH_CENTER_Y10 4419

_Static_assert(HC_LED_PIXEL_COUNT == 888U, "Expected HoneyComb map");
_Static_assert(HC_LED_COLOR_BYTES_PER_PIXEL == 3U, "Expected GRB");
_Static_assert(HC_LED_GEOMETRY_UNITS_PER_MM == 10U, "Expected 0.1 mm units");

/* 0.4 * 6.25^(position/34), Q16.16. */
static const uint32_t s_rates[] = {
    26214U, 27666U, 29198U, 30815U, 32522U, 34323U, 36223U,
    38229U, 40346U, 42581U, 44939U, 47428U, 50054U, 52826U,
    55751U, 58839U, 62097U, 65536U, 69165U, 72996U, 77038U,
    81304U, 85807U, 90559U, 95574U, 100866U, 106452U, 112347U,
    118569U, 125135U, 132065U, 139378U, 147097U, 155243U, 163840U,
};
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == CH_MAX_ACTIVITY+1U,
               "Expected 35 rates");
static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_CHAOS_PRIMARY,
    .name = "Chaos Level", .units = "", .minimum = 0, .maximum = CH_MAX_ACTIVITY,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
    uint32_t activity_q16;
    uint32_t reserved;
} ch_pose_t;
_Static_assert(sizeof(ch_pose_t) == 16U, "Unexpected pose layout");
_Static_assert(sizeof(ch_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Pose exceeds engine snapshot capacity");
typedef struct {
    bool active, prepared;
    uint32_t target, start_rate, start_activity;
    uint64_t origin_us, base_clock_us, last_elapsed_us;
    ch_pose_t pose;
} ch_runtime_t;
static ch_runtime_t s_runtime;

static uint32_t ramp_value(uint32_t start, uint32_t end, uint64_t dt)
{
    if (dt >= CH_SMOOTH_US) return end;
    return (uint32_t)(((uint64_t)start*(CH_SMOOTH_US-dt) +
                       (uint64_t)end*dt + CH_SMOOTH_US/2U)/CH_SMOOTH_US);
}

/* Integrate from a fixed ramp origin: missing frames do not change motion. */
static uint64_t integrated_us(uint64_t dt)
{
    uint64_t ramp = dt < CH_SMOOTH_US ? dt : CH_SMOOTH_US;
    uint32_t target = s_rates[s_runtime.target];
    int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    int64_t area = (int64_t)s_runtime.start_rate*(int64_t)ramp +
        diff*(int64_t)ramp*(int64_t)ramp/(int64_t)(2U*CH_SMOOTH_US);
    uint64_t rest = dt-ramp;
    return (uint64_t)area/CH_Q16 + (rest/CH_Q16)*target +
           ((rest%CH_Q16)*target)/CH_Q16;
}

static uint32_t smooth_u8(uint32_t x)
{
    return (x*x*(765U-2U*x)+32512U)/65025U;
}
static uint32_t mix_u8(uint32_t a, uint32_t b, uint32_t t)
{
    return (a*(255U-t)+b*t+127U)/255U;
}
static uint32_t clamp_u8(uint32_t x) { return x>255U?255U:x; }

/* atan(i/32), in Q16 turns. Interpolation within one octant. */
static const uint16_t s_atan[33] = {
    0U, 326U, 651U, 975U, 1297U, 1617U, 1933U, 2246U, 2555U, 2860U, 3159U, 3453U, 3742U, 4025U, 4302U, 4572U, 4836U, 5094U, 5344U, 5589U, 5826U, 6058U, 6282U, 6500U, 6712U, 6917U, 7117U, 7310U, 7498U, 7679U, 7856U, 8026U, 8192U
};
static uint32_t magnitude(int32_t v)
{
    return (uint32_t)(v<0?-v:v);
}
static uint32_t angle_turn(int32_t x, int32_t y)
{
    uint32_t ax=magnitude(x), ay=magnitude(y);
    uint32_t hi=ax>ay?ax:ay, lo=ax>ay?ay:ax;
    if (!hi) return 0U;
    uint32_t q=lo*8192U/hi;
    uint32_t idx=q>>8, frac=q&255U;
    uint32_t a=s_atan[idx];
    if (idx<32U) a+=((uint32_t)(s_atan[idx+1U]-s_atan[idx])*frac+128U)>>8;
    if (ay>ax) a=16384U-a;
    if (x<0) a=32768U-a;
    if (y<0) a=0U-a;
    return a&65535U;
}
/* Exact integer radius, computed without floating point or allocation. */
static uint32_t radius10(int32_t x, int32_t y)
{
    uint32_t ax=magnitude(x), ay=magnitude(y);
    uint32_t n=ax*ax+ay*ay;
    uint32_t result=0U, bit=1U<<30;
    while (bit>n) bit>>=2;
    while (bit) {
        if (n>=result+bit) {
            n-=result+bit;
            result=(result>>1)+bit;
        } else result>>=1;
        bit>>=2;
    }
    return result;
}
/* Q16 phase with an exact time modulus, no long-uptime overflow. */
static uint32_t phase_at(uint64_t t, uint32_t period_us)
{
    return (uint32_t)((t%period_us)*65536ULL/period_us);
}
/* Smooth peak at phase zero; continuous across the phase wrap. */
static uint32_t wave(uint32_t phase)
{
    uint32_t p=phase&65535U;
    uint32_t d=p<=32768U?p:65536U-p;
    return smooth_u8(255U-d*255U/32768U);
}
static const uint8_t s_palette[7][3]={
    {12,210,255}, {40,55,255}, {174,18,255}, {255,18,104},
    {255,105,6}, {255,210,40}, {12,210,255},
};
static uint32_t palette(uint32_t phase, unsigned channel)
{
    uint32_t q=(phase&65535U)*6U;
    uint32_t i=q>>16, f=(q&65535U)>>8;
    return mix_u8(s_palette[i][channel],s_palette[i+1U][channel],f);
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const ch_pose_t *pose)
{
    if (pose->activity_q16>CH_MAX_ACTIVITY*CH_Q16 || pose->reserved!=0U)
        return ESP_ERR_INVALID_ARG;
    uint32_t activity=pose->activity_q16*255U/(CH_MAX_ACTIVITY*CH_Q16);
    uint32_t t1=phase_at(pose->clock_us,3800000U);
    uint32_t t2=phase_at(pose->clock_us,6100000U);
    uint32_t t3=phase_at(pose->clock_us,8900000U);
    uint32_t t4=phase_at(pose->clock_us,13700000U);
    for (size_t i=0; i<count; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        /* Guard the audited coordinate domain before squaring. */
        if (p.x10>17670U || p.y10>8782U) return ESP_ERR_INVALID_STATE;
        int32_t x=(int32_t)p.x10-CH_CENTER_X10;
        int32_t y=(int32_t)p.y10-CH_CENTER_Y10;
        uint32_t r=radius10(x,y);
        uint32_t theta=angle_turn(x,y);
        uint32_t radial=r*65536U/5300U;
        /* Positive radial phase makes crests move inward. Opposite angular
         * signs make the secondary layer counter-rotate. */
        uint32_t warp=wave(theta*2U+radial/2U+t3);
        uint32_t p1=theta*3U+radial+t1+warp*105U;
        uint32_t p2=0U-theta*2U+r*65536U/3700U+t2+wave(theta+t4)*80U;
        uint32_t a=wave(p1), b=wave(p2);
        a=a*a/255U;
        b=b*b/255U;
        uint32_t texture=wave(theta*5U+radial*2U+t2+t3);
        uint32_t gain1=a*(165U+texture*90U/255U)/255U;
        uint32_t gain2=b*(40U+activity*130U/255U)/255U;
        gain2=gain2*(150U+wave(theta+radial+t4)*105U/255U)/255U;
        uint32_t hue1=theta+radial/3U+t4;
        uint32_t hue2=theta+radial/2U-t3+32768U;
        /* No angular singularity at the centre: fade arms into a soft core. */
        uint32_t inner=r>=1000U?255U:smooth_u8(r*255U/1000U);
        gain1=gain1*inner/255U;
        gain2=gain2*inner/255U;
        uint32_t core=r>=1700U?0U:smooth_u8((1700U-r)*255U/1700U);
        core=core*(70U+activity*80U/255U)/255U;
        uint32_t core_pulse=170U+wave(t1+t3)*85U/255U;
        core=core*core_pulse/255U;
        uint32_t red=clamp_u8(2U+(palette(hue1,0U)*gain1+
            palette(hue2,0U)*gain2)/255U+core*3U/4U);
        uint32_t green=clamp_u8((palette(hue1,1U)*gain1+
            palette(hue2,1U)*gain2)/255U+core*2U/3U);
        uint32_t blue=clamp_u8(5U+(palette(hue1,2U)*gain1+
            palette(hue2,2U)*gain2)/255U+core);
        uint8_t *out=grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0]=(uint8_t)green; out[1]=(uint8_t)red; out[2]=(uint8_t)blue;
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value>=0 && value<=(int32_t)CH_MAX_ACTIVITY && elapsed_us>=0 &&
           (uint64_t)elapsed_us<=CH_MAX_ELAPSED_US;
}
static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value,elapsed_us)) return ESP_ERR_INVALID_ARG;
    uint32_t pos=(uint32_t)primary_value;
    s_runtime=(ch_runtime_t){
        .active=true, .target=pos, .start_rate=s_rates[pos],
        .start_activity=pos*CH_Q16, .origin_us=(uint64_t)elapsed_us,
        .last_elapsed_us=(uint64_t)elapsed_us,
    };
    return ESP_OK;
}
static esp_err_t render(uint8_t *grb, size_t pixel_count,
                        const int32_t *parameter_values, size_t parameter_count,
                        int64_t elapsed_us)
{
    if (!grb || pixel_count!=HC_LED_PIXEL_COUNT || !parameter_values ||
        parameter_count!=1U || !valid_args(parameter_values[0],elapsed_us))
        return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active) return ESP_ERR_INVALID_STATE;
    uint64_t now=(uint64_t)elapsed_us;
    if (now<s_runtime.last_elapsed_us) return ESP_ERR_INVALID_ARG;
    uint64_t dt=now-s_runtime.origin_us;
    ch_pose_t pose={
        .clock_us=s_runtime.base_clock_us+integrated_us(dt),
        .activity_q16=ramp_value(s_runtime.start_activity,s_runtime.target*CH_Q16,dt),
        .reserved=0U,
    };
    esp_err_t err=render_pose(grb,pixel_count,&pose);
    if (err!=ESP_OK) return err;
    uint32_t target=(uint32_t)parameter_values[0];
    if (target!=s_runtime.target) {
        s_runtime.start_rate=ramp_value(s_runtime.start_rate,s_rates[s_runtime.target],dt);
        s_runtime.start_activity=pose.activity_q16;
        s_runtime.base_clock_us=pose.clock_us;
        s_runtime.origin_us=now;
        s_runtime.target=target;
    }
    s_runtime.pose=pose;
    s_runtime.last_elapsed_us=now;
    s_runtime.prepared=true;
    return ESP_OK;
}
static esp_err_t capture(uint8_t *out_snapshot, size_t snapshot_size)
{
    if (!out_snapshot || snapshot_size!=sizeof(ch_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(ch_pose_t));
    return ESP_OK;
}
static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count!=HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size!=sizeof(ch_pose_t)) return ESP_ERR_INVALID_ARG;
    ch_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}
const hc_animation_descriptor_t hc_animation_chaos={
    .id=HC_ANIMATION_CHAOS, .name="Chaos",
    .parameters=s_parameters, .parameter_count=sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id=HC_ANIMATION_PARAMETER_CHAOS_PRIMARY,
    .frame_interval_us=CH_FRAME_US, .render=render,
    .snapshot_size=sizeof(ch_pose_t), .activate=activate,
    .capture=capture, .render_frozen=render_frozen,
};
#endif /* HC_ENABLE_CHAOS */
