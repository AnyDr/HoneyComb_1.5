/* Matrix v1.0 -- HoneyComb Digital Rain.
 * Permanent independent Matrix descriptor and parameter IDs.
 * No hardware calls, extra framebuffer, allocation or floating point.
 * Internal normalized GRB; physical channel correction belongs to LED driver.
 */
#include "animation_config.h"
#if HC_ENABLE_MATRIX
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "matrix.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define MX_FRAME_US 33333U
#define MX_SMOOTH_US 500000ULL
#define MX_Q16 65536U
#define MX_MAX_ACTIVITY 34U
#define MX_MAX_ELAPSED_US ((uint64_t)INT64_MAX / 16U)
/* Actual LED bounds reported by the geometry audit, not enclosure bounds. */
#define MX_TOP_Y10 8782U
#define MX_HEIGHT10 8727U
#define MX_WIDTH10 17670U
#define MX_COLUMN_PITCH10 700U
#define MX_COLUMN_COUNT ((MX_WIDTH10 / MX_COLUMN_PITCH10) + 1U)
#define MX_COLUMN_HALF_WIDTH10 320U
#define MX_COLUMN_CORE10 160U
#define MX_STREAMS_PER_COLUMN 2U
#define MX_GLYPH_HEIGHT10 400U
#define MX_HEAD_LENGTH10 500U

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
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == MX_MAX_ACTIVITY+1U,
               "Expected 35 rates");
static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_MATRIX_PRIMARY,
    .name = "Rain Speed", .units = "", .minimum = 0, .maximum = MX_MAX_ACTIVITY,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
} mx_pose_t;
_Static_assert(sizeof(mx_pose_t) == 8U, "Unexpected pose layout");
_Static_assert(sizeof(mx_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Pose exceeds engine snapshot capacity");
typedef struct {
    bool active, prepared;
    uint32_t target, start_rate;
    uint64_t origin_us, base_clock_us, last_elapsed_us;
    mx_pose_t pose;
} mx_runtime_t;
static mx_runtime_t s_runtime;

static uint32_t ramp_value(uint32_t start, uint32_t end, uint64_t dt)
{
    if (dt >= MX_SMOOTH_US) return end;
    return (uint32_t)(((uint64_t)start*(MX_SMOOTH_US-dt) +
                       (uint64_t)end*dt + MX_SMOOTH_US/2U)/MX_SMOOTH_US);
}

/* Integrate from a fixed ramp origin: missing frames do not change motion. */
static uint64_t integrated_us(uint64_t dt)
{
    uint64_t ramp = dt < MX_SMOOTH_US ? dt : MX_SMOOTH_US;
    uint32_t target = s_rates[s_runtime.target];
    int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    int64_t area = (int64_t)s_runtime.start_rate*(int64_t)ramp +
        diff*(int64_t)ramp*(int64_t)ramp/(int64_t)(2U*MX_SMOOTH_US);
    uint64_t rest = dt-ramp;
    return (uint64_t)area/MX_Q16 + (rest/MX_Q16)*target +
           ((rest%MX_Q16)*target)/MX_Q16;
}

/* Stateless deterministic hash, not a random draw from mutable runtime. */
static uint32_t hash32(uint32_t n)
{
    n ^= n >> 16; n *= UINT32_C(0x7feb352d);
    n ^= n >> 15; n *= UINT32_C(0x846ca68b);
    return n ^ (n >> 16);
}

/* Small per-column render scratch, rebuilt from the pose on every call.
 * It is not a framebuffer and does not participate in captured state. */
typedef struct {
    int32_t head10;
    uint32_t tail10;
    uint32_t seed;
} mx_column_t;
static mx_column_t s_columns[MX_COLUMN_COUNT][MX_STREAMS_PER_COLUMN];

static uint32_t smooth_u8(uint32_t x)
{
    return (x*x*(765U-2U*x)+32512U)/65025U;
}

static void prepare_columns(uint64_t clock_us)
{
    const uint64_t sec=clock_us/1000000U;
    const uint64_t frac=clock_us%1000000U;
    for (uint32_t i=0; i<MX_COLUMN_COUNT; ++i) {
        uint32_t seed=hash32(i+UINT32_C(0x675a2e19));
        uint32_t velocity10=1800U+seed%3201U; /* 180..500 mm/s nominal */
        uint32_t cycle10=16000U+((seed>>12)%5501U);
        uint32_t offset10=hash32(seed^UINT32_C(0xaab651e3))%cycle10;
        for (uint32_t j=0; j<MX_STREAMS_PER_COLUMN; ++j) {
            uint32_t offset=offset10+j*(cycle10/2U);
            /* Reduce seconds modulo distance before multiplication. */
            uint32_t distance10=(uint32_t)(((sec%cycle10)*velocity10+
                frac*velocity10/1000000U+offset)%cycle10);
            /* Texture changes only while the whole stream is offscreen. */
            uint64_t total10=sec*velocity10+frac*velocity10/1000000U+offset;
            uint32_t epoch=(uint32_t)(total10/cycle10);
            uint32_t pattern=hash32(seed^epoch*UINT32_C(0x9e3779b9)^
                                    j*UINT32_C(0x7f4a7c15));
            s_columns[i][j]=(mx_column_t){
                .head10=(int32_t)distance10-1000,
                .tail10=2500U+pattern%2501U,
                .seed=pattern,
            };
        }
    }
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const mx_pose_t *pose)
{
    if (pose->clock_us>MX_MAX_ELAPSED_US*3U) return ESP_ERR_INVALID_ARG;
    prepare_columns(pose->clock_us);
    for (size_t i=0; i<count; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        uint32_t x=p.x10;
        if (x>MX_WIDTH10) x=MX_WIDTH10;
        uint32_t lane=x/MX_COLUMN_PITCH10;
        uint32_t local=x%MX_COLUMN_PITCH10;
        uint32_t center=MX_COLUMN_PITCH10/2U;
        uint32_t dx=local>center?local-center:center-local;
        uint32_t r=0U,g=0U,b=0U;
        int32_t down=(int32_t)MX_TOP_Y10-(int32_t)p.y10;
        /* Heads in the same lane are separated by >= 800 mm, longer
         * than either tail, so only one stream can cover a pixel. */
        if (dx<MX_COLUMN_HALF_WIDTH10 && down>=0 &&
            down<=(int32_t)MX_HEIGHT10) {
            uint32_t side=dx<=MX_COLUMN_CORE10?255U:
                smooth_u8((MX_COLUMN_HALF_WIDTH10-dx)*255U/
                          (MX_COLUMN_HALF_WIDTH10-MX_COLUMN_CORE10));
            for (uint32_t j=0; j<MX_STREAMS_PER_COLUMN; ++j) {
                const mx_column_t *col=&s_columns[lane][j];
                int32_t behind=col->head10-down;
                if (behind<0 || behind>=(int32_t)col->tail10) continue;
                uint32_t d=(uint32_t)behind;
                uint32_t fade=255U-d*255U/col->tail10;
                /* Blend linear and quadratic tail falloff for readable code. */
                fade=(fade+fade*fade/255U)/2U;
                uint32_t glyph=hash32(col->seed^(d/MX_GLYPH_HEIGHT10)*
                                      UINT32_C(0x85ebca77));
                uint32_t modulation=115U+glyph%141U;
                if (d%MX_GLYPH_HEIGHT10>=340U) modulation=modulation*35U/255U;
                uint32_t intensity=fade*modulation/255U;
                uint32_t head=d<MX_HEAD_LENGTH10?
                    smooth_u8((MX_HEAD_LENGTH10-d)*255U/MX_HEAD_LENGTH10):0U;
                g=(intensity*(255U-head)+255U*head)/255U;
                r=165U*head/255U;
                b=18U*intensity/255U+150U*head/255U;
                uint32_t leading=d<80U?smooth_u8(d*255U/80U):255U;
                uint32_t gain=side*leading/255U;
                r=r*gain/255U; g=g*gain/255U; b=b*gain/255U;
                break;
            }
        }
        uint8_t *out=grb+i*HC_LED_COLOR_BYTES_PER_PIXEL;
        out[0]=(uint8_t)g; out[1]=(uint8_t)r; out[2]=(uint8_t)b;
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value>=0 && value<=(int32_t)MX_MAX_ACTIVITY && elapsed_us>=0 &&
           (uint64_t)elapsed_us<=MX_MAX_ELAPSED_US;
}
static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value,elapsed_us)) return ESP_ERR_INVALID_ARG;
    uint32_t pos=(uint32_t)primary_value;
    s_runtime=(mx_runtime_t){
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
    mx_pose_t pose={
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
    if (!out_snapshot || snapshot_size!=sizeof(mx_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(mx_pose_t));
    return ESP_OK;
}
static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count!=HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size!=sizeof(mx_pose_t)) return ESP_ERR_INVALID_ARG;
    mx_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}
const hc_animation_descriptor_t hc_animation_matrix={
    .id=HC_ANIMATION_MATRIX, .name="Matrix",
    .parameters=s_parameters, .parameter_count=sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id=HC_ANIMATION_PARAMETER_MATRIX_PRIMARY,
    .frame_interval_us=MX_FRAME_US, .render=render,
    .snapshot_size=sizeof(mx_pose_t), .activate=activate,
    .capture=capture, .render_frozen=render_frozen,
};
#endif /* HC_ENABLE_MATRIX */
