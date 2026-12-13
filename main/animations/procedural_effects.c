/* HoneyComb V1.5 procedural adaptations of Jinny Lamp's simple effects.
 * No mutable canvas, wall-time random draws or output brightness scaling.
 * The one active procedural effect owns the ramp; frozen poses own values. */
#include "procedural_effects.h"
#if HC_ENABLE_SNOW_FALL || HC_ENABLE_CONFETTI || HC_ENABLE_HEXAGONAL_WAVES || HC_ENABLE_GLITTER_RAINBOW
#include <string.h>
#include "effect_math.h"
#include "geometry/led_geometry.h"

#define FX_WIDTH10 17670U
#define FX_MIN_Y10 55U
#define FX_TOP_Y10 8782U
#define FX_HEIGHT10 (FX_TOP_Y10 - FX_MIN_Y10)
#define FX_MAX_LEVEL (34U * 256U)

typedef struct {
    uint64_t clock_ms;
    uint32_t level_q8, phase;
} fx_pose_t;
_Static_assert(sizeof(fx_pose_t) == 16U, "Procedural pose size");
static hc_fx_ramp_t s_ramp;
static fx_pose_t s_pose;
static int64_t s_elapsed_us;
static bool s_active, s_prepared;

static esp_err_t activate(int32_t value, int64_t elapsed_us)
{
    if (value < 0 || value > 34 || elapsed_us != 0) return ESP_ERR_INVALID_ARG;
    hc_fx_ramp_reset(&s_ramp, value);
    s_elapsed_us = 0;
    s_active = true;
    s_prepared = false;
    return ESP_OK;
}

static esp_err_t capture(uint8_t *out, size_t size)
{
    if (!out || size != sizeof(s_pose)) return ESP_ERR_INVALID_ARG;
    if (!s_prepared) return ESP_ERR_INVALID_STATE;
    memcpy(out, &s_pose, size);
    return ESP_OK;
}

typedef esp_err_t (*pose_render_t)(uint8_t *, const fx_pose_t *);
static esp_err_t live(uint8_t *grb, size_t count, const int32_t *values,
                     size_t n, int64_t elapsed_us, pose_render_t render)
{
    if (!grb || count != HC_LED_PIXEL_COUNT || !values || n != 1U ||
        values[0] < 0 || values[0] > 34 || elapsed_us < 0) return ESP_ERR_INVALID_ARG;
    if (!s_active) return ESP_ERR_INVALID_STATE;
    if (elapsed_us < s_elapsed_us) return ESP_ERR_INVALID_ARG;
    uint64_t ms = (uint64_t)elapsed_us / 1000U;
    fx_pose_t pose = {.clock_ms=ms,.level_q8=hc_fx_level(&s_ramp,ms),
                      .phase=hc_fx_phase(&s_ramp,ms)};
    esp_err_t err = render(grb, &pose);
    if (err == ESP_OK) {
        hc_fx_retarget(&s_ramp, ms, values[0]);
        s_elapsed_us = elapsed_us;
        s_pose = pose;
        s_prepared = true;
    }
    return err;
}

static esp_err_t frozen(uint8_t *grb, size_t count, const uint8_t *data,
                       size_t size, pose_render_t render)
{
    if (!grb || count != HC_LED_PIXEL_COUNT || !data || size != sizeof(fx_pose_t))
        return ESP_ERR_INVALID_ARG;
    fx_pose_t pose;
    memcpy(&pose,data,size);
    if (pose.level_q8 > FX_MAX_LEVEL || pose.clock_ms > (uint64_t)INT64_MAX/1000U)
        return ESP_ERR_INVALID_ARG;
    return render(grb,&pose);
}

#if HC_ENABLE_SNOW_FALL
/* Six horizontal bins, four independent falling streams each. At most three
 * neighboring bins are inspected per LED; drift stays smaller than bin width. */
#define SN_BINS 6U
#define SN_LANES 4U
#define SN_BIN_WIDTH (FX_WIDTH10 / SN_BINS)
#define SN_RADIUS10 620U
typedef struct { int32_t x,y; uint16_t weight; } snow_particle_t;

static esp_err_t snow_fall_pose(uint8_t *grb, const fx_pose_t *pose)
{
    snow_particle_t flakes[SN_BINS][SN_LANES];
    uint32_t density = 256U + pose->level_q8*3U/34U;
    for (unsigned bin=0; bin<SN_BINS; ++bin) {
        for (unsigned lane=0; lane<SN_LANES; ++lane) {
            uint32_t stream = bin*SN_LANES+lane;
            uint32_t period=2900U+(stream*271U)%1800U;
            uint64_t clock=pose->clock_ms+stream*197U;
            uint32_t age=(uint32_t)(clock%period);
            uint32_t rnd=hc_fx_event_hash(clock/period,UINT32_C(0x534e4f57)+stream);
            int32_t x=(int32_t)(bin*SN_BIN_WIDTH+rnd%SN_BIN_WIDTH);
            int32_t drift=(int32_t)((rnd>>16)%1201U)-600;
            x += drift*(int32_t)age/(int32_t)period;
            int32_t y=(int32_t)(FX_TOP_Y10+SN_RADIUS10)-
                (int32_t)((FX_HEIGHT10+2U*SN_RADIUS10)*age/period);
            uint32_t gate=hc_fx_gate(density,lane);
            flakes[bin][lane]=(snow_particle_t){x,y,(uint16_t)(gate*(180U+((rnd>>24)%76U))>>8)};
        }
    }
    for (size_t i=0; i<HC_LED_PIXEL_COUNT; ++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        unsigned bin=hc_fx_min(p.x10/SN_BIN_WIDTH,SN_BINS-1U);
        unsigned lo=bin?bin-1U:0U, hi=hc_fx_min(bin+1U,SN_BINS-1U);
        uint32_t v=0;
        for (unsigned j=lo; j<=hi; ++j) {
            for (unsigned k=0;k<SN_LANES;++k) {
                const snow_particle_t *f=&flakes[j][k];
                if (!f->weight) continue;
                uint32_t d=hc_fx_distance((int32_t)p.x10-f->x,(int32_t)p.y10-f->y);
                if (d>=SN_RADIUS10) continue;
                uint32_t w=hc_fx_smooth(256U-d*256U/SN_RADIUS10);
                v=hc_fx_max(v,(w*f->weight+128U)>>8);
            }
        }
        grb[3U*i]=grb[3U*i+1U]=grb[3U*i+2U]=(uint8_t)v;
    }
    return ESP_OK;
}
#endif

#if HC_ENABLE_CONFETTI || HC_ENABLE_GLITTER_RAINBOW
/* Absolute-time event windows: inspect bounded past slots only. Birth offsets
 * distribute events within a slot; age and envelope are independent of FPS. */
#define POP_SLOT_MS 50U
#define POP_LANES 4U
static void events(uint8_t *grb, const fx_pose_t *p, bool glitter)
{
    uint32_t life=glitter?250U:800U, attack=glitter?25U:50U;
    uint32_t density=256U+p->level_q8*3U/34U;
    uint64_t newest=p->clock_ms/POP_SLOT_MS;
    uint32_t remainder=(uint32_t)(p->clock_ms%POP_SLOT_MS);
    for (unsigned back=0; back<=life/POP_SLOT_MS && back<=newest; ++back) {
        uint64_t slot=newest-back;
        for (unsigned lane=0; lane<POP_LANES; ++lane) {
            uint32_t gate=hc_fx_gate(density,lane);
            if (!gate) continue;
            uint32_t r=hc_fx_event_hash(slot,(glitter?UINT32_C(0x474c4954):UINT32_C(0x434f4e46))+lane);
            uint32_t offset=lane*12U+(r%12U);
            uint32_t age=back*POP_SLOT_MS+remainder;
            if (age<offset) continue;
            age-=offset;
            uint32_t w=(hc_fx_envelope(age,life,attack)*gate+128U)>>8;
            if (!w) continue;
            uint8_t *dst=grb+3U*((r>>8)%HC_LED_PIXEL_COUNT);
            if (glitter) {
                for (unsigned k=0;k<3U;++k) dst[k]=(uint8_t)hc_fx_lerp(dst[k],255U,w);
            } else {
                uint8_t rgb[3];
                hc_fx_hue((uint16_t)r,(uint8_t)((220U*w+128U)>>8),rgb);
                for (unsigned k=0;k<3U;++k) dst[k]=(uint8_t)hc_fx_max(dst[k],rgb[k]);
            }
        }
    }
}
#endif

#if HC_ENABLE_CONFETTI
static esp_err_t confetti_pose(uint8_t *grb,const fx_pose_t *p)
{
    memset(grb,0,HC_LED_PIXEL_COUNT*HC_LED_COLOR_BYTES_PER_PIXEL);
    events(grb,p,false);
    return ESP_OK;
}
#endif

#if HC_ENABLE_HEXAGONAL_WAVES
static esp_err_t hexagonal_waves_pose(uint8_t *grb,const fx_pose_t *p)
{
    /* Normals 0/60/120 degrees match segment directions 30/90/150.
     * Q10 sqrt(3), no trig or sqrt in the pixel loop. */
    uint32_t turn=p->phase>>16;
    uint32_t t=(turn<32768U?turn:65535U-turn)*2U;
    /* Q16 smoothstep gives zero velocity at the expansion/contraction reversal. */
    uint32_t offset=(uint32_t)(((uint64_t)t*t*(196608U-2U*t)+(UINT64_C(1)<<31))>>32);
    for (size_t i=0;i<HC_LED_PIXEL_COUNT;++i) {
        hc_led_geometry_point_t point;
        esp_err_t err=hc_led_geometry_get_position(i,&point);
        if (err!=ESP_OK) return err;
        int32_t x=(int32_t)point.x10-(int32_t)(FX_WIDTH10/2U);
        int32_t y=(int32_t)point.y10-(int32_t)((FX_TOP_Y10+FX_MIN_Y10)/2U);
        int32_t sy=(y*1774)/1024;
        uint32_t d=hc_fx_max(hc_fx_abs(x),hc_fx_max(hc_fx_abs((x+sy)/2),hc_fx_abs((x-sy)/2)));
        uint16_t radial=(uint16_t)(d*65536U/2600U-offset);
        uint32_t edge=hc_fx_min(radial,65536U-radial);
        uint32_t w=edge>=10000U?0U:hc_fx_smooth(256U-edge*256U/10000U);
        uint8_t v=(uint8_t)(12U+(243U*w+128U)/256U);
        hc_fx_hue((uint16_t)(d*9U+turn),v,grb+3U*i);
    }
    return ESP_OK;
}
#endif

#if HC_ENABLE_GLITTER_RAINBOW
static esp_err_t glitter_rainbow_pose(uint8_t *grb,const fx_pose_t *p)
{
    uint16_t turn=(uint16_t)((p->clock_ms%6000U)*65536U/6000U);
    for (size_t i=0;i<HC_LED_PIXEL_COUNT;++i) {
        hc_led_geometry_point_t point;
        esp_err_t err=hc_led_geometry_get_position(i,&point);
        if (err!=ESP_OK) return err;
        uint16_t hue=(uint16_t)((uint32_t)point.x10*65536U/FX_WIDTH10-turn);
        hc_fx_hue(hue,180U,grb+3U*i);
    }
    events(grb,p,true);
    return ESP_OK;
}
#endif

#if HC_ENABLE_SNOW_FALL
static const hc_animation_parameter_descriptor_t snow_fall_parameter = {
    .id=HC_ANIMATION_PARAMETER_SNOW_DENSITY, .name="Snow Density", .units="",
    .minimum=0, .maximum=34, .default_value=17, .step=1,
    .behavior=HC_ANIMATION_PARAMETER_CLAMP,
};
static esp_err_t snow_fall_render(uint8_t *grb,size_t count,const int32_t *values,
                             size_t n,int64_t elapsed_us)
{
    return live(grb,count,values,n,elapsed_us,snow_fall_pose);
}
static esp_err_t snow_fall_frozen(uint8_t *grb,size_t count,const uint8_t *data,size_t size)
{
    return frozen(grb,count,data,size,snow_fall_pose);
}
const hc_animation_descriptor_t hc_animation_snow_fall = {
    .id=HC_ANIMATION_SNOW_FALL, .name="Snow Fall",
    .parameters=&snow_fall_parameter, .parameter_count=1U,
    .primary_parameter_id=HC_ANIMATION_PARAMETER_SNOW_DENSITY,
    .frame_interval_us=33333U, .render=snow_fall_render,
    .snapshot_size=sizeof(fx_pose_t), .activate=activate, .capture=capture,
    .render_frozen=snow_fall_frozen,
};
#endif

#if HC_ENABLE_CONFETTI
static const hc_animation_parameter_descriptor_t confetti_parameter = {
    .id=HC_ANIMATION_PARAMETER_PARTICLE_DENSITY, .name="Particle Density", .units="",
    .minimum=0, .maximum=34, .default_value=17, .step=1,
    .behavior=HC_ANIMATION_PARAMETER_CLAMP,
};
static esp_err_t confetti_render(uint8_t *grb,size_t count,const int32_t *values,
                             size_t n,int64_t elapsed_us)
{
    return live(grb,count,values,n,elapsed_us,confetti_pose);
}
static esp_err_t confetti_frozen(uint8_t *grb,size_t count,const uint8_t *data,size_t size)
{
    return frozen(grb,count,data,size,confetti_pose);
}
const hc_animation_descriptor_t hc_animation_confetti = {
    .id=HC_ANIMATION_CONFETTI, .name="Confetti",
    .parameters=&confetti_parameter, .parameter_count=1U,
    .primary_parameter_id=HC_ANIMATION_PARAMETER_PARTICLE_DENSITY,
    .frame_interval_us=33333U, .render=confetti_render,
    .snapshot_size=sizeof(fx_pose_t), .activate=activate, .capture=capture,
    .render_frozen=confetti_frozen,
};
#endif

#if HC_ENABLE_HEXAGONAL_WAVES
static const hc_animation_parameter_descriptor_t hexagonal_waves_parameter = {
    .id=HC_ANIMATION_PARAMETER_EXPANSION_DYNAMICS, .name="Expansion Dynamics", .units="",
    .minimum=0, .maximum=34, .default_value=17, .step=1,
    .behavior=HC_ANIMATION_PARAMETER_CLAMP,
};
static esp_err_t hexagonal_waves_render(uint8_t *grb,size_t count,const int32_t *values,
                             size_t n,int64_t elapsed_us)
{
    return live(grb,count,values,n,elapsed_us,hexagonal_waves_pose);
}
static esp_err_t hexagonal_waves_frozen(uint8_t *grb,size_t count,const uint8_t *data,size_t size)
{
    return frozen(grb,count,data,size,hexagonal_waves_pose);
}
const hc_animation_descriptor_t hc_animation_hexagonal_waves = {
    .id=HC_ANIMATION_HEXAGONAL_WAVES, .name="Hexagonal Waves",
    .parameters=&hexagonal_waves_parameter, .parameter_count=1U,
    .primary_parameter_id=HC_ANIMATION_PARAMETER_EXPANSION_DYNAMICS,
    .frame_interval_us=33333U, .render=hexagonal_waves_render,
    .snapshot_size=sizeof(fx_pose_t), .activate=activate, .capture=capture,
    .render_frozen=hexagonal_waves_frozen,
};
#endif

#if HC_ENABLE_GLITTER_RAINBOW
static const hc_animation_parameter_descriptor_t glitter_rainbow_parameter = {
    .id=HC_ANIMATION_PARAMETER_GLITTER_INTENSITY, .name="Glitter Intensity", .units="",
    .minimum=0, .maximum=34, .default_value=17, .step=1,
    .behavior=HC_ANIMATION_PARAMETER_CLAMP,
};
static esp_err_t glitter_rainbow_render(uint8_t *grb,size_t count,const int32_t *values,
                             size_t n,int64_t elapsed_us)
{
    return live(grb,count,values,n,elapsed_us,glitter_rainbow_pose);
}
static esp_err_t glitter_rainbow_frozen(uint8_t *grb,size_t count,const uint8_t *data,size_t size)
{
    return frozen(grb,count,data,size,glitter_rainbow_pose);
}
const hc_animation_descriptor_t hc_animation_glitter_rainbow = {
    .id=HC_ANIMATION_GLITTER_RAINBOW, .name="Glitter Rainbow",
    .parameters=&glitter_rainbow_parameter, .parameter_count=1U,
    .primary_parameter_id=HC_ANIMATION_PARAMETER_GLITTER_INTENSITY,
    .frame_interval_us=33333U, .render=glitter_rainbow_render,
    .snapshot_size=sizeof(fx_pose_t), .activate=activate, .capture=capture,
    .render_frozen=glitter_rainbow_frozen,
};
#endif

#endif
