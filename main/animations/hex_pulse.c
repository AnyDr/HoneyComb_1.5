/* Hex Pulse v2.0 -- HoneyComb Animation Collection.
 * Twin pulses spread through the physical sides of the honeycomb network.
 * Rotating propagation axis with independently modulated travel/rotation speeds.
 * Logical GRB; centralized brightness and output mapping in LED driver.
 * Main-task-only; deterministic frozen pose; no heap or extra framebuffer.
 */
#include "animation_config.h"
#if HC_ENABLE_HEX_PULSE
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "hex_pulse.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define HX_FRAME_US 33333U
#define HX_SMOOTH_US 500000ULL
#define HX_Q16 65536U
#define HX_MAX_LEVEL 34U
#define HX_MAX_ELAPSED_US ((uint64_t)INT64_MAX / 16U)
_Static_assert(HC_LED_GEOMETRY_UNITS_PER_MM == 10U, "Expected 0.1 mm geometry");
_Static_assert(HC_LED_COLOR_BYTES_PER_PIXEL == 3U, "Expected GRB");

/* Speed: 0.4 * 6.25^(level/34), Q16.16. */
static const uint32_t s_rates[] = {
    26214U, 27666U, 29198U, 30815U, 32522U, 34323U, 36223U,
    38229U, 40346U, 42581U, 44939U, 47428U, 50054U, 52826U,
    55751U, 58839U, 62097U, 65536U, 69165U, 72996U, 77038U,
    81304U, 85807U, 90559U, 95574U, 100866U, 106452U, 112347U,
    118569U, 125135U, 132065U, 139378U, 147097U, 155243U, 163840U,
};
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == HX_MAX_LEVEL+1U,
               "Expected 35 pulse levels");

static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_HEX_PULSE_PRIMARY,
    .name = "Pulse Speed", .units = "", .minimum = 0, .maximum = HX_MAX_LEVEL,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t clock_us;
} hx_pose_t;
_Static_assert(sizeof(hx_pose_t) == 8U, "Unexpected Hex Pulse pose layout");
_Static_assert(sizeof(hx_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Hex Pulse pose exceeds engine snapshot capacity");

typedef struct {
    bool active;
    bool prepared;
    uint32_t target;
    uint32_t start_rate;
    uint64_t origin_us;
    uint64_t base_clock_us;
    uint64_t last_elapsed_us;
    hx_pose_t pose;
} hx_runtime_t;
static hx_runtime_t s_runtime;

static uint32_t interpolate(uint32_t a, uint32_t b, uint64_t dt)
{
    if (dt >= HX_SMOOTH_US) return b;
    return (uint32_t)(((uint64_t)a*(HX_SMOOTH_US-dt) +
                       (uint64_t)b*dt + HX_SMOOTH_US/2U)/HX_SMOOTH_US);
}

/* Integrate the linear speed ramp from its fixed origin. No per-frame
 * accumulation, so skipped frames cannot cause motion drift. */
static uint64_t integrated_us(uint64_t dt)
{
    const uint64_t ramp = dt < HX_SMOOTH_US ? dt : HX_SMOOTH_US;
    const uint32_t target = s_rates[s_runtime.target];
    const int64_t diff = (int64_t)target - (int64_t)s_runtime.start_rate;
    const int64_t area = (int64_t)s_runtime.start_rate*(int64_t)ramp +
        diff*(int64_t)ramp*(int64_t)ramp/(int64_t)(2U*HX_SMOOTH_US);
    const uint64_t rest = dt-ramp;
    return (uint64_t)area/HX_Q16 + (rest/HX_Q16)*target +
           ((rest%HX_Q16)*target)/HX_Q16;
}

/* One geometric side is twelve consecutive LED addresses in the approved
 * map. We infer vertex connections only from nearby endpoint coordinates;
 * no assumption about electrical adjacency or closed-cell membership. */
#define HX_SEGMENTS       74U
#define HX_SIDE_PIXELS    12U
#define HX_JOIN_X10       300U  /* 30 mm endpoint tolerance */
#define HX_HOP_US         180000U
#define HX_ATTACK_US      220000U
#define HX_HOLD_US        140000U
#define HX_DECAY_US       950000U
#define HX_TIP_STEP_US    18000U
#define HX_TIP_LIFE_US    260000U
#define HX_PULSE_US       (HX_ATTACK_US + HX_HOLD_US + HX_DECAY_US)
#define HX_UNKNOWN        UINT8_MAX
#define HX_HEADINGS       12U
#define HX_ROTATION_US    32000000ULL
#define HX_FLOW_KNOT_US   6000000ULL
#define HX_ROT_KNOT_US    10000000ULL
#define HX_RATE_KNOTS     12U

_Static_assert(HX_SEGMENTS * HX_SIDE_PIXELS == HC_LED_PIXEL_COUNT,
               "Expected 74 contiguous groups of 12 LEDs");

typedef struct {
    hc_led_geometry_point_t ends[2];
    uint8_t depth[HX_HEADINGS];
    uint8_t reverse[HX_HEADINGS];
} hx_edge_t;
static hx_edge_t s_edges[HX_SEGMENTS];
static uint32_t s_period_us;
static bool s_geometry_ready;

/* Direction of propagation; opposite directions are six slots apart.
 * Coordinates are scaled by 1000, with y increasing upwards. The axis
 * rotates around the lamp's center; projection ordering is translation invariant. */
static const int16_t s_directions[HX_HEADINGS][2] = {
    {1000,0},{866,500},{500,866},{0,1000},{-500,866},{-866,500},
    {-1000,0},{-866,-500},{-500,-866},{0,-1000},{500,-866},{866,-500},
};

static int32_t projection(hc_led_geometry_point_t p, unsigned heading)
{
    return (int32_t)p.x10*s_directions[heading][0] +
           (int32_t)p.y10*s_directions[heading][1];
}

static int32_t midpoint_projection(const hx_edge_t *e, unsigned heading)
{
    return (projection(e->ends[0],heading)+projection(e->ends[1],heading))/2;
}

/* Independent deterministic, pseudo-random rate knots, linearly joined.
 * Each sequence has mean Q16 exactly, including the wrap interval.
 * Thus an arbitrary skipped interval can be integrated in constant work,
 * without consuming RNG state or accumulating per-frame rounding error. */
static const uint32_t s_flow_rates[HX_RATE_KNOTS] = {
    65536U,85197U,72090U,39322U,58982U,78643U,
    91750U,52429U,45875U,68813U,62259U,65536U,
};
static const uint32_t s_rotation_rates[HX_RATE_KNOTS] = {
    65536U,95027U,78643U,32768U,42598U,72090U,
    98304U,52429U,88474U,36045U,58982U,65536U,
};

static uint64_t modulated_clock(uint64_t clock_us, const uint32_t *rates,
                                uint64_t knot_us)
{
    const uint64_t period = HX_RATE_KNOTS*knot_us;
    const uint64_t local = clock_us%period;
    const unsigned k = (unsigned)(local/knot_us);
    const uint64_t dt = local%knot_us;
    uint64_t area = 0U;
    for (unsigned i = 0; i < k; ++i) {
        area += ((uint64_t)rates[i]+rates[(i+1U)%HX_RATE_KNOTS])*knot_us/2U;
    }
    const int64_t difference = (int64_t)rates[(k+1U)%HX_RATE_KNOTS] - rates[k];
    /* knot <= 10 s, maximum rate difference <= 65536: signed product fits. */
    const int64_t partial = (int64_t)rates[k]*(int64_t)dt +
        difference*(int64_t)dt*(int64_t)dt/(int64_t)(2U*knot_us);
    area += (uint64_t)partial;
    return clock_us-local+area/HX_Q16;
}

/* Return the endpoint of b closest to a, if within the join tolerance. */
static bool connected(const hx_edge_t *a, const hx_edge_t *b, uint8_t *entry)
{
    uint32_t best = HX_JOIN_X10 * HX_JOIN_X10 + 1U;
    for (unsigned i = 0; i < 2U; ++i) {
        for (unsigned j = 0; j < 2U; ++j) {
            int32_t dx = (int32_t)a->ends[i].x10 - b->ends[j].x10;
            int32_t dy = (int32_t)a->ends[i].y10 - b->ends[j].y10;
            if (dx < -(int32_t)HX_JOIN_X10 || dx > (int32_t)HX_JOIN_X10 ||
                dy < -(int32_t)HX_JOIN_X10 || dy > (int32_t)HX_JOIN_X10) continue;
            uint32_t d2 = (uint32_t)(dx*dx + dy*dy);
            if (d2 < best) {
                best = d2;
                *entry = (uint8_t)j;
            }
        }
    }
    return best <= HX_JOIN_X10 * HX_JOIN_X10;
}

/* BFS over geometric sides, not DATA order. Only 74 queue bytes on stack;
 * no adjacency matrix or per-pixel cache. Disconnected components use a
 * deterministic spatial delay rather than being left permanently dark. */
static uint8_t build_depths(unsigned side, size_t seed)
{
    uint8_t queue[HX_SEGMENTS];
    size_t read = 0U, write = 0U;
    uint8_t deepest = 0U;
    for (size_t i = 0; i < HX_SEGMENTS; ++i) {
        s_edges[i].depth[side] = HX_UNKNOWN;
        bool backwards = projection(s_edges[i].ends[0],side) >
                         projection(s_edges[i].ends[1],side);
        s_edges[i].reverse[side] = (uint8_t)backwards;
    }
    s_edges[seed].depth[side] = 0U;
    queue[write++] = (uint8_t)seed;
    while (read < write) {
        size_t parent = queue[read++];
        for (size_t i = 0; i < HX_SEGMENTS; ++i) {
            uint8_t entry = 0U;
            if (s_edges[i].depth[side] != HX_UNKNOWN ||
                !connected(&s_edges[parent], &s_edges[i], &entry)) continue;
            s_edges[i].depth[side] = (uint8_t)(s_edges[parent].depth[side] + 1U);
            s_edges[i].reverse[side] = entry;
            queue[write++] = (uint8_t)i;
        }
    }
    int32_t origin = midpoint_projection(&s_edges[seed],side);
    for (size_t i = 0; i < HX_SEGMENTS; ++i) {
        if (s_edges[i].depth[side] == HX_UNKNOWN) {
            int32_t p = midpoint_projection(&s_edges[i],side);
            uint32_t dist = (uint32_t)(p > origin ? p-origin : origin-p);
            uint32_t depth = (dist+600000U)/1200000U;
            s_edges[i].depth[side] = (uint8_t)(depth < HX_SEGMENTS ? depth : HX_SEGMENTS-1U);
        }
        if (s_edges[i].depth[side] > deepest) deepest = s_edges[i].depth[side];
    }
    return deepest;
}

static esp_err_t initialize_geometry(void)
{
    if (s_geometry_ready) return ESP_OK;
    for (size_t i = 0; i < HX_SEGMENTS; ++i) {
        esp_err_t err = hc_led_geometry_get_position(i*HX_SIDE_PIXELS, &s_edges[i].ends[0]);
        if (err != ESP_OK) return err;
        err = hc_led_geometry_get_position(i*HX_SIDE_PIXELS + HX_SIDE_PIXELS-1U,
                                           &s_edges[i].ends[1]);
        if (err != ESP_OK) return err;
        if (s_edges[i].ends[0].x10 == s_edges[i].ends[1].x10 &&
            s_edges[i].ends[0].y10 == s_edges[i].ends[1].y10) return ESP_ERR_INVALID_STATE;
    }
    uint32_t max_depth = 0U;
    for (unsigned h = 0; h < HX_HEADINGS; ++h) {
        size_t seed = 0U;
        for (size_t i = 1U; i < HX_SEGMENTS; ++i) {
            if (midpoint_projection(&s_edges[i],h) <
                midpoint_projection(&s_edges[seed],h)) seed = i;
        }
        uint32_t depth = build_depths(h,seed);
        if (depth > max_depth) max_depth = depth;
    }
    s_period_us = max_depth * HX_HOP_US + HX_PULSE_US + 450000U;
    s_geometry_ready = true;
    return ESP_OK;
}

static uint32_t smooth_u8(uint32_t x)
{
    return (x*x*(765U-2U*x)+32512U)/65025U;
}

/* Shared envelope illuminates an entire side, not a row of individual dots. */
static uint32_t envelope(uint32_t age)
{
    if (age < HX_ATTACK_US) return smooth_u8(age*255U/HX_ATTACK_US);
    if (age < HX_ATTACK_US + HX_HOLD_US) return 255U;
    if (age >= HX_PULSE_US) return 0U;
    return smooth_u8((HX_PULSE_US-age)*255U/HX_DECAY_US);
}

/* A narrow bright leading accent travels along the geometric side. */
static uint32_t tip(uint32_t age, uint32_t offset)
{
    if (age < offset) return 0U;
    uint32_t t = age-offset;
    if (t >= HX_TIP_LIFE_US) return 0U;
    if (t < 80000U) return smooth_u8(t*255U/80000U);
    return smooth_u8((HX_TIP_LIFE_US-t)*255U/(HX_TIP_LIFE_US-80000U));
}

/* Color changes only between complete waves, never during an active pulse.
 * Left and right waves are staggered; their overlapping fields add. */
static const uint8_t s_colors[2][2][3] = {
    {{0U, 190U, 255U}, {40U, 255U, 125U}},
    {{255U, 95U, 8U}, {170U, 35U, 255U}},
};

static uint8_t sat_u8(uint32_t x) { return (uint8_t)(x > 255U ? 255U : x); }

static esp_err_t render_pose(uint8_t *grb, size_t count, const hx_pose_t *pose)
{
    if (!s_geometry_ready || count != HC_LED_PIXEL_COUNT) return ESP_ERR_INVALID_STATE;
    uint32_t phase[2];
    const uint8_t *colors[2];
    /* Compute phase and palette without overflowing even for arbitrary snapshots. */
    const uint64_t flow_clock = modulated_clock(pose->clock_us,s_flow_rates,HX_FLOW_KNOT_US);
    const uint64_t rotation_clock = modulated_clock(pose->clock_us,s_rotation_rates,HX_ROT_KNOT_US);
    const uint64_t sector = (rotation_clock%HX_ROTATION_US)*HX_HEADINGS;
    const unsigned heading = (unsigned)(sector/HX_ROTATION_US);
    const uint32_t mix = smooth_u8((uint32_t)((sector%HX_ROTATION_US)*255U/HX_ROTATION_US));
    uint64_t cycle = flow_clock / s_period_us;
    phase[0] = (uint32_t)(flow_clock % s_period_us);
    colors[0] = s_colors[0][cycle & 1U];
    uint32_t shifted = phase[0] + s_period_us/2U;
    colors[1] = s_colors[1][(cycle + (shifted >= s_period_us ? 1U : 0U)) & 1U];
    phase[1] = shifted % s_period_us;
    for (size_t i = 0; i < HX_SEGMENTS; ++i) {
        uint32_t age[2] = {HX_PULSE_US, HX_PULSE_US};
        uint32_t base[2] = {0U, 0U};
        unsigned h0[2], h1[2];
        for (unsigned k = 0; k < 2U; ++k) {
            h0[k] = (heading+k*(HX_HEADINGS/2U))%HX_HEADINGS;
            h1[k] = (h0[k]+1U)%HX_HEADINGS;
            /* Interpolate geometric arrival times, not completed RGB frames.
             * No hard switching of BFS trees as the axis turns. */
            uint32_t depth = (uint32_t)s_edges[i].depth[h0[k]]*(255U-mix) +
                             (uint32_t)s_edges[i].depth[h1[k]]*mix;
            uint32_t delay = depth*HX_HOP_US/255U;
            if (phase[k] >= delay) age[k] = phase[k]-delay;
            base[k] = envelope(age[k]);
        }
        for (uint32_t j = 0; j < HX_SIDE_PIXELS; ++j) {
            uint32_t rgb[3] = {0U, 0U, 0U};
            for (unsigned k = 0; k < 2U; ++k) {
                if (age[k] >= HX_PULSE_US) continue;
                uint32_t along = s_edges[i].reverse[h0[k]] ? HX_SIDE_PIXELS-1U-j : j;
                uint32_t spark = tip(age[k], along*HX_TIP_STEP_US);
                if (s_edges[i].reverse[h0[k]] != s_edges[i].reverse[h1[k]]) {
                    uint32_t opposite = tip(age[k],(HX_SIDE_PIXELS-1U-along)*HX_TIP_STEP_US);
                    spark = (spark*(255U-mix)+opposite*mix+127U)/255U;
                }
                for (unsigned c = 0; c < 3U; ++c) {
                    /* The core of a traveling accent is pale, not a hard white flash. */
                    uint32_t tint = colors[k][c];
                    uint32_t body = tint*base[k]*210U/(255U*255U);
                    uint32_t highlight = (tint+255U)*spark*85U/(2U*255U*255U);
                    rgb[c] += body + highlight;
                }
            }
            uint8_t *out = grb + (i*HX_SIDE_PIXELS+j)*HC_LED_COLOR_BYTES_PER_PIXEL;
            out[0] = sat_u8(rgb[1]);
            out[1] = sat_u8(rgb[0]);
            out[2] = sat_u8(rgb[2]);
        }
    }
    return ESP_OK;
}

static bool valid_args(int32_t value, int64_t elapsed_us)
{
    return value >= 0 && value <= (int32_t)HX_MAX_LEVEL && elapsed_us >= 0 &&
           (uint64_t)elapsed_us <= HX_MAX_ELAPSED_US;
}

static esp_err_t activate(int32_t primary_value, int64_t elapsed_us)
{
    if (!valid_args(primary_value, elapsed_us)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = initialize_geometry();
    if (err != ESP_OK) return err;
    const uint32_t pos = (uint32_t)primary_value;
    s_runtime = (hx_runtime_t){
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
    const hx_pose_t pose = {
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
    if (!out_snapshot || snapshot_size != sizeof(hx_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active || !s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out_snapshot,&s_runtime.pose,sizeof(hx_pose_t));
    return ESP_OK;
}

static esp_err_t render_frozen(uint8_t *grb, size_t pixel_count,
                               const uint8_t *snapshot, size_t snapshot_size)
{
    if (!grb || pixel_count != HC_LED_PIXEL_COUNT || !snapshot ||
        snapshot_size != sizeof(hx_pose_t)) return ESP_ERR_INVALID_ARG;
    hx_pose_t pose;
    memcpy(&pose,snapshot,sizeof(pose));
    return render_pose(grb,pixel_count,&pose);
}

const hc_animation_descriptor_t hc_animation_hex_pulse = {
    .id = HC_ANIMATION_HEX_PULSE,
    .name = "Hex Pulse",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_HEX_PULSE_PRIMARY,
    .frame_interval_us = HX_FRAME_US,
    .render = render,
    .snapshot_size = sizeof(hx_pose_t),
    .activate = activate,
    .capture = capture,
    .render_frozen = render_frozen,
};
#endif /* HC_ENABLE_HEX_PULSE */
