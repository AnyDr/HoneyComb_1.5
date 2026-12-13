/* Meteor v1.0 -- HoneyComb Animation Collection.
 * Deterministic meteor shower; virtual time and smoothed density in frozen pose.
 * Source geometry 0.1 mm, spatial fields rounded to mm; normalized GRB.
 * Main-task-only. No allocations, floating point or additional framebuffer.
 */
#include "animation_config.h"
#if HC_ENABLE_METEOR
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "meteor.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define MT_FRAME_US 33333U
#define MT_SMOOTH_US 500000ULL
#define MT_Q16 65536U
#define MT_MAX_ACTIVITY 34U
#define MT_MAX_ELAPSED_US ((uint64_t)INT64_MAX / 16U)
#define MT_STREAMS 6U
#define MT_LIFE_US 5800000ULL
#define MT_MAX_FRAGMENTS (MT_STREAMS * 2U)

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
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == MT_MAX_ACTIVITY+1U,
               "Expected 35 rates");
static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_METEOR_PRIMARY,
    .name = "Meteor Activity", .units = "", .minimum = 0, .maximum = MT_MAX_ACTIVITY,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
    uint32_t activity_q16;
    uint32_t reserved;
} mt_pose_t;
_Static_assert(sizeof(mt_pose_t) == 16U, "Unexpected pose layout");
_Static_assert(sizeof(mt_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Pose exceeds engine snapshot capacity");
typedef struct {
    bool active, prepared;
    uint32_t target, start_rate, start_activity_q16;
    uint64_t origin_us, base_clock_us, last_elapsed_us;
    mt_pose_t pose;
} mt_runtime_t;
static mt_runtime_t s_runtime;

static uint32_t ramp_value(uint32_t start, uint32_t end, uint64_t dt)
{
    if (dt >= MT_SMOOTH_US) return end;
    return (uint32_t)(((uint64_t)start*(MT_SMOOTH_US-dt) +
                       (uint64_t)end*dt + MT_SMOOTH_US/2U)/MT_SMOOTH_US);
}

/* Integrate from a fixed ramp origin: missing frames do not change motion. */
static uint64_t integrated_us(uint64_t dt)
{
    uint64_t ramp = dt < MT_SMOOTH_US ? dt : MT_SMOOTH_US;
    uint32_t target = s_rates[s_runtime.target];
    int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    int64_t area = (int64_t)s_runtime.start_rate*(int64_t)ramp +
        diff*(int64_t)ramp*(int64_t)ramp/(int64_t)(2U*MT_SMOOTH_US);
    uint64_t rest = dt-ramp;
    return (uint64_t)area/MT_Q16 + (rest/MT_Q16)*target +
           ((rest%MT_Q16)*target)/MT_Q16;
}

static uint32_t smooth_u8(uint32_t x)
{
    return (x*x*(765U-2U*x)+32512U)/65025U;
}
static uint32_t clamp_u8(uint32_t x) { return x>255U?255U:x; }

/* Six deterministic streams. Their periods exceed the maximum event lifetime,
 * so each stream has at most one live body. Offsets stagger the initial rain. */
static const uint32_t s_period_us[MT_STREAMS]={6100000U,7300000U,6700000U,
                                               7900000U,6500000U,8700000U};
static const uint32_t s_offset_us[MT_STREAMS]={2200000U,4800000U,3600000U,
                                               900000U,5200000U,1700000U};
static const uint8_t s_colors[][3]={
    {42,164,255}, {60,245,230}, {145,108,255},
    {255,153,49}, {255,218,122}, {100,202,255},
};
/* Unit direction vectors in Q8, all directed downward in the source map.
 * Signs of X vary; Y points down because the geometry origin is lower left. */
static const int16_t s_directions[][2]={
    {181,-181}, {-181,-181}, {114,-229}, {-114,-229},
    {64,-248}, {-64,-248}, {155,-204}, {-155,-204},
};

typedef struct {
    int32_t x, y;                 /* mm; may lie outside the lamp */
    int16_t ux, uy;               /* Q8 direction */
    uint16_t length, width;       /* mm */
    uint8_t opacity, color;
} mt_body_t;
typedef struct {
    int32_t x, y;
    uint16_t radius;
    uint8_t opacity, color;
} mt_fragment_t;

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= UINT32_C(0x7feb352d);
    x ^= x >> 15; x *= UINT32_C(0x846ca68b);
    return x ^ (x >> 16);
}
static uint32_t abs32(int32_t x) { return (uint32_t)(x<0 ? -x : x); }
static uint32_t fade(uint64_t elapsed, uint64_t duration)
{
    return elapsed>=duration ? 255U : smooth_u8((uint32_t)(elapsed*255U/duration));
}
/* Two streams at minimum, four at midpoint, six at maximum. Extra streams
 * fade in over the intervening parameter range rather than popping into view. */
static uint32_t stream_gain(unsigned stream, uint32_t activity)
{
    if (stream<2U) return 255U;
    uint32_t span=17U*MT_Q16/2U;
    uint32_t threshold=(stream-2U)*span;
    if (activity<=threshold) return 0U;
    if (activity>=threshold+span) return 255U;
    return smooth_u8((activity-threshold)*255U/span);
}

static void make_body(unsigned stream, uint64_t event, uint64_t age,
                      uint32_t gain, mt_body_t *body,
                      mt_fragment_t *fragments, size_t *fragment_count)
{
    uint32_t seed=hash32((uint32_t)event ^ hash32((uint32_t)(event>>32)) ^
                        ((uint32_t)stream+1U)*UINT32_C(0x9e3779b9));
    uint32_t h=hash32(seed^UINT32_C(0x38f2c51d));
    unsigned direction=(unsigned)(seed%8U);
    int32_t ux=s_directions[direction][0], uy=s_directions[direction][1];
    int32_t speed=500+(int32_t)(h%301U); /* mm per virtual second */
    int32_t vx=ux*speed/256, vy=uy*speed/256;
    int32_t cx=250+(int32_t)((seed>>8)%1268U), cy=442;
    int32_t ms=(int32_t)(age/1000U)-2600;
    uint32_t envelope=fade(age,350000U)*fade(MT_LIFE_US-age,600000U)/255U;
    uint32_t opacity=envelope*gain/255U;
    *body=(mt_body_t){
        .x=cx+vx*ms/1000, .y=cy+vy*ms/1000,
        .ux=(int16_t)ux, .uy=(int16_t)uy,
        .length=(uint16_t)(280U+(h>>10)%221U),
        .width=(uint16_t)(48U+(h>>22)%23U),
        .opacity=(uint8_t)opacity,
        .color=(uint8_t)((seed>>24)%6U),
    };
    /* On selected events, one or two embers break away from the head.
     * Their velocity drops and they drift perpendicular to its trajectory. */
    if ((seed&3U)==0U || opacity==0U) return;
    uint64_t split=1450000ULL+(uint64_t)(h%901U)*1000ULL;
    unsigned n=1U+((seed>>5)&1U);
    for (unsigned j=0;j<n;++j) {
        uint64_t birth=split+(uint64_t)j*220000ULL;
        if (age<birth || age-birth>=1050000ULL) continue;
        uint64_t fage=age-birth;
        int32_t dt=(int32_t)(fage/1000U);
        int32_t at=(int32_t)(birth/1000U)-2600;
        int32_t side=j==0U?1:-1;
        uint32_t energy=fade(fage,100000U)*fade(1050000ULL-fage,950000U)/255U;
        energy=energy*opacity/255U*(j==0U?190U:130U)/255U;
        fragments[*fragment_count]=(mt_fragment_t){
            .x=cx+vx*at/1000+vx*dt/1600+side*(-uy)*dt/2100,
            .y=cy+vy*at/1000+vy*dt/1600+side*ux*dt/2100,
            .radius=(uint16_t)(30U+(h>>16)%14U),
            .opacity=(uint8_t)energy, .color=body->color,
        };
        ++*fragment_count;
    }
}

static void add_color(uint32_t rgb[3], unsigned color, uint32_t weight, uint32_t white)
{
    /* weight and white are 0..255; saturate only after all bodies are summed. */
    for (unsigned c=0;c<3U;++c) {
        uint32_t tint=((uint32_t)s_colors[color][c]*(255U-white)+255U*white+127U)/255U;
        rgb[c]+=tint*weight/255U;
    }
}
static void add_body(uint32_t rgb[3], int32_t x, int32_t y, const mt_body_t *b)
{
    int32_t dx=x-b->x, dy=y-b->y;
    uint32_t ax=abs32(dx), ay=abs32(dy);
    uint32_t reach=(uint32_t)b->length+b->width;
    if (ax>reach || ay>reach) return;
    uint32_t width=b->width;
    uint32_t d2=(uint32_t)(dx*dx+dy*dy);
    uint32_t radius2=width*width;
    /* White-hot core, colored outer halo. */
    if (d2<radius2) {
        uint32_t f=(radius2-d2)*255U/radius2;
        uint32_t weight=smooth_u8(f)*b->opacity/255U;
        add_color(rgb,b->color,weight,f*f/255U);
    }
    /* Tapered wake behind the head; projection onto direction and normal. */
    int32_t lag=-(dx*b->ux+dy*b->uy)/256;
    if (lag<0 || (uint32_t)lag>=b->length) return;
    uint32_t cross=abs32((dx*b->uy-dy*b->ux)/256);
    uint32_t remaining=b->length-(uint32_t)lag;
    uint32_t tail_width=12U+(width-12U)*remaining/b->length;
    if (cross>=tail_width) return;
    uint32_t axial=smooth_u8(remaining*255U/b->length);
    uint32_t radial=smooth_u8((tail_width-cross)*255U/tail_width);
    uint32_t weight=axial*radial/255U*b->opacity/255U;
    /* Core is already rendered, but the wake is colored and additive. */
    add_color(rgb,b->color,weight*210U/255U,axial/5U);
}
static void add_fragment(uint32_t rgb[3], int32_t x, int32_t y, const mt_fragment_t *f)
{
    int32_t dx=x-f->x,dy=y-f->y;
    uint32_t radius=f->radius;
    if (abs32(dx)>=radius || abs32(dy)>=radius) return;
    uint32_t d2=(uint32_t)(dx*dx+dy*dy), r2=radius*radius;
    if (d2>=r2) return;
    uint32_t v=smooth_u8((r2-d2)*255U/r2)*f->opacity/255U;
    add_color(rgb,f->color,v,80U);
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const mt_pose_t *pose)
{
    /* One bounded local scene, no framebuffer or mutable geometry cache. */
    mt_body_t bodies[MT_STREAMS];
    mt_fragment_t fragments[MT_MAX_FRAGMENTS];
    size_t used=0, fragment_count=0;
    for (unsigned s=0;s<MT_STREAMS;++s) {
        uint32_t gain=stream_gain(s,pose->activity_q16);
        if (gain==0U) continue;
        uint64_t clock=pose->clock_us+s_offset_us[s];
        uint64_t event=clock/s_period_us[s],age=clock%s_period_us[s];
        if (age>=MT_LIFE_US) continue;
        make_body(s,event,age,gain,&bodies[used],fragments,&fragment_count);
        if (bodies[used].opacity!=0U) ++used;
    }
    for (size_t i=0;i<count;++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        /* Audited 888-pixel bounds; round 0.1 mm source units to nearest mm. */
        if (p.x10>17670U || p.y10>8782U) return ESP_ERR_INVALID_STATE;
        int32_t x=(int32_t)((p.x10+5U)/10U),y=(int32_t)((p.y10+5U)/10U);
        uint32_t rgb[3]={0U,0U,0U};
        for (size_t k=0;k<used;++k) add_body(rgb,x,y,&bodies[k]);
        for (size_t k=0;k<fragment_count;++k) add_fragment(rgb,x,y,&fragments[k]);
        uint8_t *out=grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0]=(uint8_t)clamp_u8(rgb[1]);
        out[1]=(uint8_t)clamp_u8(rgb[0]);
        out[2]=(uint8_t)clamp_u8(rgb[2]);
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value>=0 && value<=(int32_t)MT_MAX_ACTIVITY && elapsed_us>=0 &&
           (uint64_t)elapsed_us<=MT_MAX_ELAPSED_US;
}
static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value,elapsed_us)) return ESP_ERR_INVALID_ARG;
    uint32_t pos=(uint32_t)primary_value;
    s_runtime=(mt_runtime_t){
        .active=true, .target=pos, .start_rate=s_rates[pos],
        .start_activity_q16=pos*MT_Q16,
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
    mt_pose_t pose={
        .clock_us=s_runtime.base_clock_us+integrated_us(dt),
        .activity_q16=ramp_value(s_runtime.start_activity_q16, s_runtime.target*MT_Q16, dt),
        .reserved=0U,
    };
    esp_err_t err=render_pose(grb,pixel_count,&pose);
    if (err!=ESP_OK) return err;
    uint32_t target=(uint32_t)parameter_values[0];
    if (target!=s_runtime.target) {
        s_runtime.start_rate=ramp_value(s_runtime.start_rate,s_rates[s_runtime.target],dt);
        s_runtime.start_activity_q16=pose.activity_q16;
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
    if (!out_snapshot || snapshot_size!=sizeof(mt_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(mt_pose_t));
    return ESP_OK;
}
static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count!=HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size!=sizeof(mt_pose_t)) return ESP_ERR_INVALID_ARG;
    mt_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    if (pose.activity_q16>MT_MAX_ACTIVITY*MT_Q16 || pose.reserved!=0U ||
        pose.clock_us>MT_MAX_ELAPSED_US*3U)
        return ESP_ERR_INVALID_ARG;
    return render_pose(grb,pixel_count,&pose);
}
const hc_animation_descriptor_t hc_animation_meteor={
    .id=HC_ANIMATION_METEOR, .name="Meteor",
    .parameters=s_parameters, .parameter_count=sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id=HC_ANIMATION_PARAMETER_METEOR_PRIMARY,
    .frame_interval_us=MT_FRAME_US, .render=render,
    .snapshot_size=sizeof(mt_pose_t), .activate=activate,
    .capture=capture, .render_frozen=render_frozen,
};
#endif /* HC_ENABLE_METEOR */
