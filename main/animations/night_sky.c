/* Night Sky v1.0 — HoneyComb Animation Collection.
 * Normalized GRB only. All time values are microseconds; geometry is 0.1 mm.
 * Main-task-only runtime; frozen rendering uses a copied procedural pose. */
#include "animation_config.h"
#if HC_ENABLE_NIGHT_SKY

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "night_sky.h"
#include "geometry/led_geometry.h"
#include "board_config.h"

#define NS_FRAME_US             33333U
#define NS_SMOOTH_US            500000ULL
#define NS_Q16                  65536U
#define NS_MAX_ACTIVITY         34U
#define NS_MIN_STARS            12U
#define NS_MAX_STARS            96U
#define NS_SEGMENTS             74U
#define NS_LEDS_PER_SEGMENT     12U
#define NS_DENSITY_FADE         4U
#define NS_STAR_PERIOD_MIN_US   8000000U
#define NS_STAR_PERIOD_SPAN_US  22000000U
#define NS_METEOR_SLOT_US       90000000ULL
#define NS_METEOR_OFFSET_US     30000000ULL
#define NS_METEOR_JITTER_US     30000000U
#define NS_METEOR_START_X10     10800
#define NS_METEOR_MAX_AGE_US    4000000ULL
#define NS_NO_METEOR            UINT64_MAX
/* Bound arithmetic even for unrealistic elapsed times (over 18,000 years). */
#define NS_MAX_ELAPSED_US       ((uint64_t)INT64_MAX / 16U)

_Static_assert(HC_LED_PIXEL_COUNT == NS_SEGMENTS * NS_LEDS_PER_SEGMENT,
               "Night Sky requires the HoneyComb 74 x 12 LED map");
_Static_assert(HC_LED_COLOR_BYTES_PER_PIXEL == 3U, "Night Sky requires GRB");
_Static_assert(HC_LED_GEOMETRY_UNITS_PER_MM == 10U, "Expected 0.1 mm coordinates");
_Static_assert(NS_MAX_STARS <= 2U * NS_SEGMENTS, "Star addresses must remain unique");

/* Q16.16 rates: 5^(position/34) and 10^(position/34).
 * Density is linear. No pow(), floating point or random SDK calls at runtime. */
typedef struct { uint32_t stars, meteors; } ns_rates_t;
static const ns_rates_t s_rates[] = {
    {65536U,65536U}, {68713U,70128U}, {72044U,75042U},
    {75536U,80300U}, {79198U,85926U}, {83037U,91947U},
    {87062U,98390U}, {91282U,105284U}, {95707U,112661U},
    {100346U,120555U}, {105211U,129002U}, {110311U,138041U},
    {115658U,147714U}, {121264U,158064U}, {127143U,169139U},
    {133306U,180991U}, {139768U,193673U}, {146543U,207243U},
    {153647U,221764U}, {161095U,237303U}, {168904U,253931U},
    {177091U,271723U}, {185676U,290763U}, {194676U,311136U},
    {204113U,332937U}, {214007U,356266U}, {224381U,381229U},
    {235258U,407941U}, {246662U,436525U}, {258619U,467112U},
    {271155U,499842U}, {284300U,534866U}, {298081U,572343U},
    {312530U,612447U}, {327680U,655360U},
};
_Static_assert(sizeof(s_rates)/sizeof(s_rates[0]) == NS_MAX_ACTIVITY + 1U,
               "Night Sky requires all 35 activity positions");

static const hc_animation_parameter_descriptor_t s_parameters[] = {{
    .id = HC_ANIMATION_PARAMETER_NIGHT_SKY_ACTIVITY,
    .name = "Activity", .units = "", .minimum = 0, .maximum = NS_MAX_ACTIVITY,
    .default_value = 17, .step = 1, .behavior = HC_ANIMATION_PARAMETER_CLAMP,
}};

typedef struct {
    uint64_t star_clock_us;
    uint64_t meteor_id;
    uint64_t meteor_age_us;
    uint32_t activity_q16;
    uint32_t reserved;
} ns_pose_t;
_Static_assert(sizeof(ns_pose_t) == 32U, "Unexpected Night Sky pose layout");
_Static_assert(sizeof(ns_pose_t) <= HC_ANIMATION_SNAPSHOT_MAX_BYTES,
               "Night Sky pose exceeds engine snapshot capacity");

typedef struct {
    bool active;
    bool prepared;
    uint32_t target;
    uint32_t start_activity_q16;
    ns_rates_t start_rates;
    uint64_t ramp_origin_us;
    uint64_t base_star_us;
    uint64_t base_meteor_us;
    uint64_t last_elapsed_us;
    uint64_t last_meteor_clock_us;
    uint64_t meteor_started_us;
    ns_pose_t pose;
} ns_runtime_t;
static ns_runtime_t s_runtime;

/* Immutable deterministic hash; unsigned overflow is intentional. */
static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    return x ^ (x >> 16);
}

static uint32_t event_hash(uint64_t id)
{
    return hash32((uint32_t)id ^ hash32((uint32_t)(id >> 32) ^ 0x61c88647U));
}

static uint32_t lerp_q16(uint32_t a, uint32_t b, uint64_t t)
{
    if (t >= NS_SMOOTH_US) return b;
    return (uint32_t)(((uint64_t)a * (NS_SMOOTH_US - t) +
                       (uint64_t)b * t + NS_SMOOTH_US/2U) / NS_SMOOTH_US);
}

/* Integrate a linear rate ramp from its fixed origin, independent of frame
 * delivery. Split the constant-rate product to avoid long-uptime overflow. */
static uint64_t integrated_us(uint32_t from, uint32_t to, uint64_t dt)
{
    uint64_t r = dt < NS_SMOOTH_US ? dt : NS_SMOOTH_US;
    int64_t difference = (int64_t)to - (int64_t)from;
    int64_t area = (int64_t)from * (int64_t)r +
        difference * (int64_t)r * (int64_t)r / (int64_t)(2U * NS_SMOOTH_US);
    uint64_t rest = dt - r;
    return (uint64_t)area / NS_Q16 + (rest / NS_Q16) * to +
           ((rest % NS_Q16) * to) / NS_Q16;
}

static uint64_t meteor_clock_at(uint64_t t)
{
    return s_runtime.base_meteor_us + integrated_us(s_runtime.start_rates.meteors,
           s_rates[s_runtime.target].meteors, t - s_runtime.ramp_origin_us);
}

/* One event per 90 s virtual slot, with independent 30 s jitter.
 * Successive events are separated by 60..120 virtual seconds. */
static uint64_t meteor_threshold(uint64_t id)
{
    return id * NS_METEOR_SLOT_US + NS_METEOR_OFFSET_US +
           event_hash(id) % NS_METEOR_JITTER_US;
}

static bool latest_meteor(uint64_t clock, uint64_t *id, uint64_t *threshold)
{
    uint64_t slot = clock / NS_METEOR_SLOT_US;
    uint64_t mark = meteor_threshold(slot);
    if (clock < mark) {
        if (slot == 0U) return false;
        mark = meteor_threshold(--slot);
    }
    *id = slot; *threshold = mark;
    return true;
}

/* Recover the event's real crossing time even if a frame was skipped.
 * Binary search is bounded by the width of uint64_t, never by event count. */
static uint64_t crossing_time(uint64_t lo, uint64_t hi, uint64_t threshold)
{
    for (unsigned i = 0; i < 64U && lo < hi; ++i) {
        uint64_t mid = lo + (hi - lo)/2U;
        if (meteor_clock_at(mid) < threshold) lo = mid + 1U;
        else hi = mid;
    }
    return lo;
}

static uint32_t mul_q16(uint32_t a, uint32_t b)
{
    return (uint32_t)(((uint64_t)a * b + NS_Q16/2U) / NS_Q16);
}

static uint32_t smooth_q16(uint32_t x)
{
    return mul_q16(mul_q16(x, x), 3U*NS_Q16 - 2U*x);
}

static uint8_t scale8(uint8_t v, uint32_t level)
{
    return (uint8_t)(((uint32_t)v * level + 127U)/255U);
}

static uint8_t sat_add(uint8_t a, uint8_t b)
{
    unsigned sum = (unsigned)a + b;
    return (uint8_t)(sum > 255U ? 255U : sum);
}

/* First 74 ranks visit each electrical segment once. Next 22 use a second
 * distinct pixel on those segments. No duplicates, no table or allocation. */
static size_t star_address(unsigned rank)
{
    unsigned segment = ((rank % NS_SEGMENTS)*29U + 17U) % NS_SEGMENTS;
    unsigned local = hash32(segment ^ 0x93d765abU) % NS_LEDS_PER_SEGMENT;
    if (rank >= NS_SEGMENTS) local = (local + 6U) % NS_LEDS_PER_SEGMENT;
    return segment * NS_LEDS_PER_SEGMENT + local;
}

static uint32_t star_coverage(unsigned rank, uint32_t activity)
{
    if (rank < NS_MIN_STARS) return NS_Q16;
    /* Four overlapping fade ranks; all extra stars are off at MIN and fully
     * on at MAX. A continuous density ramp avoids re-randomizing positions. */
    uint32_t progress = activity * (NS_MAX_STARS - NS_MIN_STARS +
                         NS_DENSITY_FADE - 1U) / NS_MAX_ACTIVITY;
    uint32_t begin = (rank - NS_MIN_STARS)*NS_Q16;
    if (progress <= begin) return 0;
    uint32_t alpha = (progress - begin)/NS_DENSITY_FADE;
    return alpha >= NS_Q16 ? NS_Q16 : smooth_q16(alpha);
}

static void render_stars(uint8_t *grb, const ns_pose_t *pose)
{
    for (unsigned i = 0; i < NS_MAX_STARS; ++i) {
        uint32_t coverage = star_coverage(i, pose->activity_q16);
        if (!coverage) continue;
        uint32_t h = hash32(i ^ 0xb5297a4dU);
        uint32_t period = NS_STAR_PERIOD_MIN_US + h % (NS_STAR_PERIOD_SPAN_US + 1U);
        uint32_t offset = hash32(h ^ 0x68e31da4U) % period;
        uint32_t tick = (uint32_t)((pose->star_clock_us % period + offset) % period);
        uint32_t phase = (uint32_t)((uint64_t)tick * NS_Q16 / period);
        uint32_t triangle = phase <= NS_Q16/2U ? 2U*phase : 2U*(NS_Q16-phase);
        uint32_t pulse = smooth_q16(triangle);
        pulse = mul_q16(pulse, pulse);
        uint32_t peak = 120U + (hash32(h ^ 0x19a64c27U) % 136U);
        uint32_t floor = 10U + (h >> 24) % 25U;
        uint32_t level = floor + mul_q16(peak-floor, pulse);
        level = mul_q16(level, coverage);
        uint8_t r=237U, g=243U, b=255U;
        uint32_t color = hash32(h ^ 0x243f6a88U) % 100U;
        if (color < 15U) { r=255U; g=214U; b=160U; }
        else if (color < 40U) { r=157U; g=191U; b=255U; }
        uint8_t *p = grb + star_address(i)*HC_LED_COLOR_BYTES_PER_PIXEL;
        p[0]=scale8(g,level); p[1]=scale8(r,level); p[2]=scale8(b,level);
    }
}

static esp_err_t render_meteor(uint8_t *grb, size_t count, const ns_pose_t *pose)
{
    if (pose->meteor_id == NS_NO_METEOR || pose->meteor_age_us >= NS_METEOR_MAX_AGE_US)
        return ESP_OK;
    uint32_t h = event_hash(pose->meteor_id);
    uint32_t detail = hash32(h ^ 0xa341316cU);
    /* Eight shallow diagonal directions, approximately unit length in Q10. */
    int32_t dx = (h & 1U) ? 993 : 916;
    int32_t dy = (h & 1U) ? 248 : 458;
    if (h & 2U) dx = -dx;
    if (h & 4U) dy = -dy;
    int32_t cy = 2800 + (int32_t)(detail % 3201U);
    int32_t speed = 7000 + (int32_t)(hash32(detail) % 5001U);
    int32_t tail = 2000 + (int32_t)(hash32(detail ^ 0x3c6ef372U) % 2001U);
    int32_t width = 150 + (int32_t)(hash32(detail ^ 0x9e3779b9U) % 101U);
    int32_t head = -NS_METEOR_START_X10 +
        (int32_t)((uint64_t)speed * pose->meteor_age_us / 1000000U);
    if (head > NS_METEOR_START_X10 + tail + width) return ESP_OK;
    for (size_t i = 0; i < count; ++i) {
        hc_led_geometry_point_t point;
        esp_err_t err = hc_led_geometry_get_position(i, &point);
        if (err != ESP_OK) return err;
        int32_t x = (int32_t)point.x10 - 8835;
        int32_t y = (int32_t)point.y10 - cy;
        int32_t along = (x*dx + y*dy)/1024;
        int32_t cross = (-x*dy + y*dx)/1024;
        if (cross < 0) cross = -cross;
        int32_t behind = head - along;
        if (behind < -width || behind >= tail || cross >= width) continue;
        uint32_t head_alpha = 0, tail_alpha = 0;
        int32_t distance = behind < 0 ? -behind : behind;
        if (distance < width) {
            uint32_t longitudinal = (uint32_t)(width-distance)*255U/(uint32_t)width;
            uint32_t lateral = (uint32_t)(width-cross)*255U/(uint32_t)width;
            head_alpha = longitudinal*lateral/255U;
        }
        if (behind >= 0) {
            int32_t tail_width = width - (width*2/3)*behind/tail;
            if (cross < tail_width) {
                uint32_t longitudinal = (uint32_t)(tail-behind)*255U/(uint32_t)tail;
                uint32_t lateral = (uint32_t)(tail_width-cross)*255U/(uint32_t)tail_width;
                tail_alpha = longitudinal*longitudinal/255U*lateral/255U;
            }
        }
        uint8_t *p = grb + i*HC_LED_COLOR_BYTES_PER_PIXEL;
        /* Blue tail and colder white head, composed with saturating addition. */
        uint8_t g = sat_add(scale8(150U,tail_alpha),scale8(240U,head_alpha));
        uint8_t r = sat_add(scale8(70U,tail_alpha),scale8(225U,head_alpha));
        uint8_t b = sat_add(scale8(255U,tail_alpha),scale8(255U,head_alpha));
        p[0]=sat_add(p[0],g); p[1]=sat_add(p[1],r); p[2]=sat_add(p[2],b);
    }
    return ESP_OK;
}

static esp_err_t render_pose(uint8_t *grb, size_t count, const ns_pose_t *pose)
{
    if (!grb || count != HC_LED_PIXEL_COUNT || !pose ||
        pose->activity_q16 > NS_MAX_ACTIVITY*NS_Q16 || pose->reserved != 0U ||
        (pose->meteor_id != NS_NO_METEOR && pose->meteor_age_us >= NS_METEOR_MAX_AGE_US))
        return ESP_ERR_INVALID_ARG;
    memset(grb, 0, count*HC_LED_COLOR_BYTES_PER_PIXEL);
    render_stars(grb, pose);
    return render_meteor(grb, count, pose);
}

static bool valid_settings(int32_t value, int64_t elapsed_us)
{
    return value >= 0 && value <= (int32_t)NS_MAX_ACTIVITY && elapsed_us >= 0 &&
           (uint64_t)elapsed_us <= NS_MAX_ELAPSED_US;
}

static esp_err_t activate(int32_t value, int64_t elapsed_us)
{
    if (!valid_settings(value, elapsed_us)) return ESP_ERR_INVALID_ARG;
    memset(&s_runtime, 0, sizeof(s_runtime));
    s_runtime.active = true;
    s_runtime.target = (uint32_t)value;
    s_runtime.start_activity_q16 = (uint32_t)value * NS_Q16;
    s_runtime.start_rates = s_rates[value];
    s_runtime.ramp_origin_us = (uint64_t)elapsed_us;
    s_runtime.last_elapsed_us = (uint64_t)elapsed_us;
    return ESP_OK;
}

static esp_err_t render(uint8_t *grb, size_t count, const int32_t *values,
                        size_t parameter_count, int64_t elapsed_us)
{
    if (!grb || count != HC_LED_PIXEL_COUNT || !values || parameter_count != 1U ||
        !valid_settings(values[0], elapsed_us)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.active) return ESP_ERR_INVALID_STATE;
    uint64_t now = (uint64_t)elapsed_us;
    if (now < s_runtime.last_elapsed_us) return ESP_ERR_INVALID_ARG;
    uint64_t dt = now - s_runtime.ramp_origin_us;
    ns_rates_t target = s_rates[s_runtime.target];
    ns_pose_t pose = {
        .star_clock_us = s_runtime.base_star_us + integrated_us(s_runtime.start_rates.stars,
                                                               target.stars, dt),
        .meteor_id = NS_NO_METEOR, .meteor_age_us = 0,
        .activity_q16 = lerp_q16(s_runtime.start_activity_q16, s_runtime.target*NS_Q16, dt),
        .reserved = 0,
    };
    uint64_t clock = meteor_clock_at(now);
    uint64_t started = s_runtime.meteor_started_us;
    uint64_t id, threshold;
    if (latest_meteor(clock, &id, &threshold)) {
        if (threshold > s_runtime.last_meteor_clock_us)
            started = crossing_time(s_runtime.last_elapsed_us, now, threshold);
        uint64_t age = now - started;
        if (age < NS_METEOR_MAX_AGE_US) { pose.meteor_id = id; pose.meteor_age_us = age; }
    }
    esp_err_t err = render_pose(grb, count, &pose);
    if (err != ESP_OK) return err;
    /* Commit only after successful rendering. Retarget from this exact pose,
     * preserving the virtual clocks and rates at the moment of change. */
    if ((uint32_t)values[0] != s_runtime.target) {
        s_runtime.start_rates.stars = lerp_q16(s_runtime.start_rates.stars,target.stars,dt);
        s_runtime.start_rates.meteors = lerp_q16(s_runtime.start_rates.meteors,target.meteors,dt);
        s_runtime.start_activity_q16 = pose.activity_q16;
        s_runtime.base_star_us = pose.star_clock_us;
        s_runtime.base_meteor_us = clock;
        s_runtime.ramp_origin_us = now;
        s_runtime.target = (uint32_t)values[0];
    }
    s_runtime.last_elapsed_us = now;
    s_runtime.last_meteor_clock_us = clock;
    s_runtime.meteor_started_us = started;
    s_runtime.pose = pose;
    s_runtime.prepared = true;
    return ESP_OK;
}

static esp_err_t capture(uint8_t *out, size_t size)
{
    if (!out || size != sizeof(ns_pose_t)) return ESP_ERR_INVALID_ARG;
    if (!s_runtime.prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out, &s_runtime.pose, sizeof(ns_pose_t));
    return ESP_OK;
}

static esp_err_t render_frozen(uint8_t *grb, size_t count, const uint8_t *data, size_t size)
{
    if (!data || size != sizeof(ns_pose_t)) return ESP_ERR_INVALID_ARG;
    ns_pose_t pose;
    memcpy(&pose, data, sizeof(pose));
    return render_pose(grb, count, &pose);
}

const hc_animation_descriptor_t hc_animation_night_sky = {
    .id = HC_ANIMATION_NIGHT_SKY,
    .name = "Night Sky",
    .parameters = s_parameters,
    .parameter_count = sizeof(s_parameters)/sizeof(s_parameters[0]),
    .primary_parameter_id = HC_ANIMATION_PARAMETER_NIGHT_SKY_ACTIVITY,
    .frame_interval_us = NS_FRAME_US,
    .render = render,
    .snapshot_size = sizeof(ns_pose_t),
    .activate = activate,
    .capture = capture,
    .render_frozen = render_frozen,
};
#endif /* HC_ENABLE_NIGHT_SKY */
