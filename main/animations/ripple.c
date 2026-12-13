/* Ripple v1.0 -- HoneyComb Animation Collection.
 * Expanding wave packets from deterministic independent drop sources.
 * All geometry in 0.1 mm; normalized GRB output, main-task-only lifecycle.
 * No allocations, hardware calls, extra framebuffer or floating point.
 */
#include "animation_config.h"
#if HC_ENABLE_RIPPLE
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "ripple.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define RP_FRAME_US 33333U
#define RP_SMOOTH_US 500000ULL
#define RP_Q16 65536U
#define RP_MAX_ACTIVITY 34U
#define RP_MAX_ELAPSED_US ((uint64_t)INT64_MAX / 16U)
#define RP_SOURCE_COUNT 3U
#define RP_MAX_PACKETS (RP_SOURCE_COUNT * 2U)
#define RP_LIFETIME_US 6800000ULL
#define RP_SPEED10 2700U /* 270 mm/s at nominal virtual speed. */
#define RP_HALF_WAVE10 1000U /* 100 mm between crest and trough. */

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
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == RP_MAX_ACTIVITY+1U,
               "Expected 35 rates");
static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_RIPPLE_PRIMARY,
    .name = "Ripple Activity", .units = "", .minimum = 0, .maximum = RP_MAX_ACTIVITY,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
} rp_pose_t;
_Static_assert(sizeof(rp_pose_t) == 8U, "Unexpected pose layout");
_Static_assert(sizeof(rp_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Pose exceeds engine snapshot capacity");
typedef struct {
    bool active, prepared;
    uint32_t target, start_rate;
    uint64_t origin_us, base_clock_us, last_elapsed_us;
    rp_pose_t pose;
} rp_runtime_t;
static rp_runtime_t s_runtime;

static uint32_t ramp_value(uint32_t start, uint32_t end, uint64_t dt)
{
    if (dt >= RP_SMOOTH_US) return end;
    return (uint32_t)(((uint64_t)start*(RP_SMOOTH_US-dt) +
                       (uint64_t)end*dt + RP_SMOOTH_US/2U)/RP_SMOOTH_US);
}

/* Integrate from a fixed ramp origin: missing frames do not change motion. */
static uint64_t integrated_us(uint64_t dt)
{
    uint64_t ramp = dt < RP_SMOOTH_US ? dt : RP_SMOOTH_US;
    uint32_t target = s_rates[s_runtime.target];
    int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    int64_t area = (int64_t)s_runtime.start_rate*(int64_t)ramp +
        diff*(int64_t)ramp*(int64_t)ramp/(int64_t)(2U*RP_SMOOTH_US);
    uint64_t rest = dt-ramp;
    return (uint64_t)area/RP_Q16 + (rest/RP_Q16)*target +
           ((rest%RP_Q16)*target)/RP_Q16;
}

static uint32_t smooth_u8(uint32_t x)
{
    return (x*x*(765U-2U*x)+32512U)/65025U;
}
static uint32_t clamp_u8(uint32_t x) { return x>255U?255U:x; }

/* Three independent event streams; every event is indexed by virtual time.
 * At most two events per stream overlap. No RNG state or catch-up loops. */
static const uint32_t s_period_us[RP_SOURCE_COUNT] = {5200000U,6100000U,7300000U};
static const uint32_t s_offset_us[RP_SOURCE_COUNT] = {0U,1400000U,3100000U};
static const uint8_t s_colors[5][3] = {
    {12,170,255}, {10,235,205}, {65,105,255},
    {145,65,255}, {115,225,255},
};
typedef struct {
    hc_led_geometry_point_t center;
    uint32_t radius10;
    uint32_t amplitude;
    uint8_t color;
} rp_packet_t;

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= UINT32_C(0x7feb352d);
    x ^= x >> 15; x *= UINT32_C(0x846ca68b);
    return x ^ (x >> 16);
}
static bool valid_point(hc_led_geometry_point_t p)
{
    /* Audited 888-LED map, 0.1 mm. Bounds also protect squared distance. */
    return p.x10 <= 17670U && p.y10 <= 8782U;
}
static uint32_t isqrt32(uint32_t n)
{
    uint32_t result=0U, bit=1U<<30;
    while (bit>n) bit>>=2;
    while (bit) {
        if (n>=result+bit) { n-=result+bit; result=(result>>1)+bit; }
        else result>>=1;
        bit>>=2;
    }
    return result;
}
static esp_err_t make_packet(unsigned stream, uint64_t event, uint64_t age,
                             rp_packet_t *out)
{
    uint32_t seed=hash32((uint32_t)event ^ hash32((uint32_t)(event>>32)) ^
                        ((uint32_t)stream+1U)*UINT32_C(0x9e3779b9));
    /* Select a real LED as a drop origin, not a random empty cell. */
    size_t address=(size_t)(seed%HC_LED_PIXEL_COUNT);
    esp_err_t err=hc_led_geometry_get_position(address,&out->center);
    if (err!=ESP_OK) return err;
    if (!valid_point(out->center)) return ESP_ERR_INVALID_STATE;
    out->radius10=(uint32_t)(age*RP_SPEED10/1000000ULL);
    out->color=(uint8_t)(hash32(seed^UINT32_C(0x5b8d9f21))%5U);
    uint32_t amplitude=220U+(seed>>24)%36U;
    /* Smooth birth, continuous radial decay, and a smooth terminal fade. */
    uint32_t birth=age>=180000ULL?255U:smooth_u8((uint32_t)(age*255U/180000ULL));
    uint64_t remain=RP_LIFETIME_US-age;
    uint32_t end=remain>=1400000ULL?255U:smooth_u8((uint32_t)(remain*255U/1400000ULL));
    uint32_t decay=255U-out->radius10*115U/18360U;
    out->amplitude=amplitude*birth/255U*end/255U*decay/255U;
    return ESP_OK;
}

/* A three-crest wave packet with two intervening negative troughs.
 * Positive/negative amplitudes are combined BEFORE conversion to light.
 * Lag is distance behind the moving leading crest in tenths of a mm. */
static int32_t wave_at(int32_t lag)
{
    static const int16_t peaks[7]={0,255,-150,180,-100,105,0};
    if (lag<=-(int32_t)RP_HALF_WAVE10 || lag>=5*(int32_t)RP_HALF_WAVE10)
        return 0;
    uint32_t u=(uint32_t)(lag+(int32_t)RP_HALF_WAVE10);
    uint32_t i=u/RP_HALF_WAVE10;
    int32_t f=(int32_t)smooth_u8((u%RP_HALF_WAVE10)*255U/RP_HALF_WAVE10);
    return ((int32_t)peaks[i]*(255-f)+(int32_t)peaks[i+1U]*f)/255;
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const rp_pose_t *pose)
{
    rp_packet_t packets[RP_MAX_PACKETS];
    size_t used=0;
    for (unsigned s=0; s<RP_SOURCE_COUNT; ++s) {
        if (pose->clock_us<s_offset_us[s]) continue;
        uint64_t local=pose->clock_us-s_offset_us[s];
        uint64_t event=local/s_period_us[s];
        uint64_t age=local%s_period_us[s];
        for (unsigned k=0;k<2U;++k) {
            if (age>=RP_LIFETIME_US) break;
            esp_err_t err=make_packet(s,event,age,&packets[used]);
            if (err!=ESP_OK) return err;
            if (packets[used].amplitude!=0U) ++used;
            if (event==0U) break;
            --event;
            age+=s_period_us[s];
        }
    }
    for (size_t i=0;i<count;++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        if (!valid_point(p)) return ESP_ERR_INVALID_STATE;
        int32_t sum=0;
        uint32_t positive=0U, rgb[3]={0U,0U,0U};
        for (size_t k=0;k<used;++k) {
            const rp_packet_t *w=&packets[k];
            int32_t dx=(int32_t)p.x10-(int32_t)w->center.x10;
            int32_t dy=(int32_t)p.y10-(int32_t)w->center.y10;
            uint32_t d2=(uint32_t)(dx*dx)+(uint32_t)(dy*dy);
            uint32_t outer=w->radius10+RP_HALF_WAVE10;
            uint32_t inner=w->radius10>5U*RP_HALF_WAVE10?
                           w->radius10-5U*RP_HALF_WAVE10:0U;
            /* Skip pixels outside the compact wave packet before square root. */
            if (d2>=outer*outer || d2<inner*inner) continue;
            int32_t lag=(int32_t)w->radius10-(int32_t)isqrt32(d2);
            int32_t v=wave_at(lag)*(int32_t)w->amplitude/255;
            sum+=v;
            if (v>0) {
                uint32_t weight=(uint32_t)v;
                positive+=weight;
                for (unsigned c=0;c<3U;++c)
                    rgb[c]+=weight*s_colors[w->color][c];
            }
        }
        /* Dark water; the signed superposition cancels crests at intersections.
         * Constructive overlap produces a lighter, brighter highlight. */
        uint32_t color[3]={1U,3U,9U};
        if (sum>0 && positive>0U) {
            uint32_t gain=clamp_u8((uint32_t)sum);
            uint32_t white=(sum>190)?clamp_u8((uint32_t)(sum-190)*2U):0U;
            white=white/3U;
            for (unsigned c=0;c<3U;++c) {
                uint32_t hue=rgb[c]/positive;
                hue=(hue*(255U-white)+255U*white+127U)/255U;
                color[c]=clamp_u8(color[c]+hue*gain/255U);
            }
        }
        uint8_t *out=grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0]=(uint8_t)color[1]; out[1]=(uint8_t)color[0]; out[2]=(uint8_t)color[2];
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value>=0 && value<=(int32_t)RP_MAX_ACTIVITY && elapsed_us>=0 &&
           (uint64_t)elapsed_us<=RP_MAX_ELAPSED_US;
}
static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value,elapsed_us)) return ESP_ERR_INVALID_ARG;
    uint32_t pos=(uint32_t)primary_value;
    s_runtime=(rp_runtime_t){
        .active=true, .target=pos, .start_rate=s_rates[pos],
        .origin_us=(uint64_t)elapsed_us,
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
    rp_pose_t pose={
        .clock_us=s_runtime.base_clock_us+integrated_us(dt),
    };
    esp_err_t err=render_pose(grb,pixel_count,&pose);
    if (err!=ESP_OK) return err;
    uint32_t target=(uint32_t)parameter_values[0];
    if (target!=s_runtime.target) {
        s_runtime.start_rate=ramp_value(s_runtime.start_rate,s_rates[s_runtime.target],dt);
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
    if (!out_snapshot || snapshot_size!=sizeof(rp_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(rp_pose_t));
    return ESP_OK;
}
static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count!=HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size!=sizeof(rp_pose_t)) return ESP_ERR_INVALID_ARG;
    rp_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}
const hc_animation_descriptor_t hc_animation_ripple={
    .id=HC_ANIMATION_RIPPLE, .name="Ripple",
    .parameters=s_parameters, .parameter_count=sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id=HC_ANIMATION_PARAMETER_RIPPLE_PRIMARY,
    .frame_interval_us=RP_FRAME_US, .render=render,
    .snapshot_size=sizeof(rp_pose_t), .activate=activate,
    .capture=capture, .render_frozen=render_frozen,
};
#endif /* HC_ENABLE_RIPPLE */
