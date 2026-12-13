/* Waterfall v1.0 -- HoneyComb Animation Collection.
 * Continuous downward flow, layered streams, glints and turbulent foot foam.
 * All geometry in 0.1 mm; normalized GRB output, main-task-only lifecycle.
 * No allocations, hardware calls, extra framebuffer or floating point.
 */
#include "animation_config.h"
#if HC_ENABLE_WATERFALL
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "waterfall.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define WF_FRAME_US 33333U
#define WF_SMOOTH_US 500000ULL
#define WF_Q16 65536U
#define WF_MAX_ACTIVITY 34U
#define WF_MAX_ELAPSED_US ((uint64_t)INT64_MAX / 16U)
/* Actual LED bounds reported by the geometry audit, not enclosure bounds. */
#define WF_BOTTOM_Y10 55U
#define WF_HEIGHT10 8727U
#define WF_FLOW_SPEED10 4300U /* nominal virtual speed: 430 mm/s */
#define WF_FINE_SPEED10 6900U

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
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == WF_MAX_ACTIVITY+1U,
               "Expected 35 rates");
static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_WATERFALL_PRIMARY,
    .name = "Flow", .units = "", .minimum = 0, .maximum = WF_MAX_ACTIVITY,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
    uint32_t activity_q16;
    uint32_t reserved;
} wf_pose_t;
_Static_assert(sizeof(wf_pose_t) == 16U, "Unexpected pose layout");
_Static_assert(sizeof(wf_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Pose exceeds engine snapshot capacity");
typedef struct {
    bool active, prepared;
    uint32_t target, start_rate, start_activity;
    uint64_t origin_us, base_clock_us, last_elapsed_us;
    wf_pose_t pose;
} wf_runtime_t;
static wf_runtime_t s_runtime;

static uint32_t ramp_value(uint32_t start, uint32_t end, uint64_t dt)
{
    if (dt >= WF_SMOOTH_US) return end;
    return (uint32_t)(((uint64_t)start*(WF_SMOOTH_US-dt) +
                       (uint64_t)end*dt + WF_SMOOTH_US/2U)/WF_SMOOTH_US);
}

/* Integrate from a fixed ramp origin: missing frames do not change motion. */
static uint64_t integrated_us(uint64_t dt)
{
    uint64_t ramp = dt < WF_SMOOTH_US ? dt : WF_SMOOTH_US;
    uint32_t target = s_rates[s_runtime.target];
    int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    int64_t area = (int64_t)s_runtime.start_rate*(int64_t)ramp +
        diff*(int64_t)ramp*(int64_t)ramp/(int64_t)(2U*WF_SMOOTH_US);
    uint64_t rest = dt-ramp;
    return (uint64_t)area/WF_Q16 + (rest/WF_Q16)*target +
           ((rest%WF_Q16)*target)/WF_Q16;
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

/* Periodic 256x256 lattice: explicit unsigned wrap is intentional.
 * Independent seeds prevent the broad sheet and fine glints from locking. */
static uint32_t lattice(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t h = (x&255U)*UINT32_C(0x9e3779b1) ^
                 (y&255U)*UINT32_C(0x85ebca77) ^ seed;
    h ^= h>>16; h *= UINT32_C(0x7feb352d);
    h ^= h>>15; h *= UINT32_C(0x846ca68b);
    return (h^(h>>16))>>24;
}
static uint32_t noise(uint32_t x_q8, uint32_t y_q8, uint32_t seed)
{
    uint32_t x=x_q8>>8, y=y_q8>>8;
    uint32_t fx=smooth_u8(x_q8&255U), fy=smooth_u8(y_q8&255U);
    uint32_t a=mix_u8(lattice(x,y,seed),lattice(x+1U,y,seed),fx);
    uint32_t b=mix_u8(lattice(x,y+1U,seed),lattice(x+1U,y+1U,seed),fx);
    return mix_u8(a,b,fy);
}

/* Travel in lattice Q8 units, modulo the full lattice. Split seconds and
 * fraction to avoid overflow on long uptimes. Speed in 0.1 mm/virtual sec. */
static uint32_t scroll(uint64_t t, uint32_t speed10, uint32_t cell10)
{
    uint64_t seconds=t/1000000U;
    uint64_t fraction=t%1000000U;
    uint64_t units_q8=(seconds % ((uint64_t)cell10*256U))*speed10*256U +
                       fraction*speed10*256U/1000000U;
    return (uint32_t)(units_q8/cell10)&65535U;
}

/* Cold deep water -> saturated blue -> turquoise -> pale water highlights.
 * RGB order here; the renderer explicitly writes GRB. */
static const uint8_t s_palette[9][3] = {
    {  1,   3,  14}, {  2,  10,  42}, {  3,  27,  92},
    {  4,  55, 162}, {  5, 103, 210}, {  8, 166, 232},
    { 24, 213, 242}, { 95, 235, 250}, {205, 248, 255},
};
static uint32_t palette_channel(uint32_t energy, unsigned c)
{
    uint32_t i=energy>>5, f=(energy&31U)*255U/31U;
    return mix_u8(s_palette[i][c],s_palette[i+1U][c],f);
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const wf_pose_t *pose)
{
    if (pose->activity_q16>WF_MAX_ACTIVITY*WF_Q16 || pose->reserved!=0U)
        return ESP_ERR_INVALID_ARG;
    uint32_t activity=pose->activity_q16*255U/(WF_MAX_ACTIVITY*WF_Q16);
    /* y increases upwards. Sampling y+scroll moves the pattern DOWN. */
    uint32_t broad_scroll=scroll(pose->clock_us,WF_FLOW_SPEED10,3800U);
    uint32_t fine_scroll=scroll(pose->clock_us,WF_FINE_SPEED10,1450U);
    uint32_t foam_x=scroll(pose->clock_us,1700U,650U);
    uint32_t foam_y=scroll(pose->clock_us,2400U,900U);
    uint32_t foam_height10=850U+activity*1700U/255U;
    for (size_t i=0; i<count; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        uint32_t x=p.x10;
        uint32_t y=p.y10>WF_BOTTOM_Y10?(uint32_t)p.y10-WF_BOTTOM_Y10:0U;
        if (y>WF_HEIGHT10) y=WF_HEIGHT10;
        /* Anisotropic noise: narrow horizontally, long vertically.
         * Broad moving channels and smaller, faster streaks. */
        uint32_t bx=x*256U/1750U;
        uint32_t by=y*256U/3800U+broad_scroll;
        uint32_t sheet=noise(bx,by,UINT32_C(0x15472a91));
        uint32_t fx=x*256U/410U+(sheet*3U/4U);
        uint32_t fy=y*256U/1450U+fine_scroll;
        uint32_t fine=noise(fx,fy,UINT32_C(0x76c91bd3));
        uint32_t glint=fine>175U?smooth_u8((fine-175U)*255U/80U):0U;
        uint32_t energy=25U+sheet*(111U+activity*36U/255U)/255U+
            fine*(54U+activity*15U/255U)/255U+
            glint*(29U+activity*18U/255U)/255U;
        energy=clamp_u8(energy);
        uint32_t r=palette_channel(energy,0U);
        uint32_t g=palette_channel(energy,1U);
        uint32_t b=palette_channel(energy,2U);
        /* Turbulent foam rises from the bottom. Its uneven boundary and
         * moving patches are intentionally independent of the fall streaks. */
        if (y<foam_height10) {
            uint32_t depth=smooth_u8((foam_height10-y)*255U/foam_height10);
            uint32_t churn=noise(x*256U/650U+foam_x,
                                 y*256U/900U-foam_y,UINT32_C(0x21bd907f));
            uint32_t bubble=churn>75U?smooth_u8((churn-75U)*255U/180U):0U;
            uint32_t foam=depth*bubble/255U;
            foam=foam*(120U+activity*110U/255U)/255U;
            r=mix_u8(r,200U,foam);
            g=mix_u8(g,244U,foam);
            b=mix_u8(b,255U,foam);
        }
        uint8_t *out=grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0]=(uint8_t)g; out[1]=(uint8_t)r; out[2]=(uint8_t)b;
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value>=0 && value<=(int32_t)WF_MAX_ACTIVITY && elapsed_us>=0 &&
           (uint64_t)elapsed_us<=WF_MAX_ELAPSED_US;
}
static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value,elapsed_us)) return ESP_ERR_INVALID_ARG;
    uint32_t pos=(uint32_t)primary_value;
    s_runtime=(wf_runtime_t){
        .active=true, .target=pos, .start_rate=s_rates[pos],
        .start_activity=pos*WF_Q16, .origin_us=(uint64_t)elapsed_us,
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
    wf_pose_t pose={
        .clock_us=s_runtime.base_clock_us+integrated_us(dt),
        .activity_q16=ramp_value(s_runtime.start_activity,s_runtime.target*WF_Q16,dt),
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
    if (!out_snapshot || snapshot_size!=sizeof(wf_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(wf_pose_t));
    return ESP_OK;
}
static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count!=HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size!=sizeof(wf_pose_t)) return ESP_ERR_INVALID_ARG;
    wf_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}
const hc_animation_descriptor_t hc_animation_waterfall={
    .id=HC_ANIMATION_WATERFALL, .name="Waterfall",
    .parameters=s_parameters, .parameter_count=sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id=HC_ANIMATION_PARAMETER_WATERFALL_PRIMARY,
    .frame_interval_us=WF_FRAME_US, .render=render,
    .snapshot_size=sizeof(wf_pose_t), .activate=activate,
    .capture=capture, .render_frozen=render_frozen,
};
#endif /* HC_ENABLE_WATERFALL */
