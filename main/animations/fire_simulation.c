/* Stateful Fire Simulation, adapted from the seven-layer Jinny Lamp concept.
 * HoneyComb has a wide physical XY map, not Jinny's rectangular LED canvas.
 * All coordinates within this simulation use Q8 grid-cell units.
 * Fixed simulation steps and interpolation are independent of output FPS.
 * Reference: JinnyLamp ad53ed8aaf8ea93b30f78ad7e75988de90c6fc67,
 * main/fx_effects_fire.c. No hardware calls or per-frame allocation. */
#include "fire_simulation.h"
#if HC_ENABLE_FIRE_SIMULATION
#include <string.h>
#include "effect_math.h"
#include "geometry/led_geometry.h"
#include "diagnostic_config.h"

#define F_W 48U
#define F_H 24U
#define F_STEP_MS 40U
#define F_CATCHUP 3U
#define F_TONGUES 4U
#define F_ISLANDS 3U
#define F_PETALS 5U
#define F_SPARKS 12U
#define F_SHAPES (F_TONGUES+1U+F_ISLANDS+F_PETALS+F_SPARKS)
#define F_XMAX ((F_W-1U)*256U)
#define F_YMAX ((F_H-1U)*256U)
#define F_WIDTH10 17670U
#define F_MIN_Y10 55U
#define F_HEIGHT10 8727U
#define F_MAX_LEVEL (34U*256U)

enum { FIELD=0, TONGUE, JET, ISLAND, CROWN, PETAL, SPARK, LAYER_COUNT };
typedef struct { uint16_t x,y; } fire_point_t;
typedef struct { int32_t x,y; uint16_t radius,weight; uint8_t layer; } fire_shape_t;
typedef struct {
    uint64_t birth_ms;
    int16_t x,y,vx,vy;
    uint16_t life_ms;
    bool active;
} fire_particle_t;

static fire_point_t s_map[HC_LED_PIXEL_COUNT];
static bool s_map_ready, s_active;
static uint8_t s_heat[2][F_H][F_W];
static unsigned s_current;
static fire_particle_t s_particles[F_PETALS+F_SPARKS];
static uint32_t s_rng;
static uint64_t s_tick;
static int64_t s_last_elapsed;
static hc_fx_ramp_t s_ramp;
static hc_fire_simulation_stats_t s_stats;
_Static_assert(F_W*F_H*2U==2304U, "Approved two heat fields");
_Static_assert(sizeof(s_map)==3552U, "Expected Q8 geometry cache");
_Static_assert(sizeof(s_heat)+sizeof(s_map)+sizeof(s_particles)+7992U+256U <= 16U*1024U,
               "Fire state and three normalized frame storage budget");

static const hc_animation_parameter_descriptor_t s_parameter = {
    .id=HC_ANIMATION_PARAMETER_FIRE_INTENSITY, .name="Fire Intensity", .units="",
    .minimum=0, .maximum=34, .default_value=17, .step=1,
    .behavior=HC_ANIMATION_PARAMETER_CLAMP,
};

static void add(uint64_t *v,uint64_t delta)
{
    *v=delta>UINT64_MAX-*v?UINT64_MAX:*v+delta;
}

void hc_fire_simulation_get_stats(hc_fire_simulation_stats_t *out)
{
    if (out) *out=s_stats;
}

static uint32_t random32(void)
{
    uint32_t x=s_rng;
    x^=x<<13; x^=x>>17; x^=x<<5;
    s_rng=x;
    return x;
}

static uint32_t ignition(uint64_t ms)
{
    return ms>=650U?256U:(uint32_t)ms*256U/650U;
}

static int32_t clamp_coord(int32_t v,uint32_t maximum)
{
    if (v<0) return 0;
    return (uint32_t)v>maximum?(int32_t)maximum:v;
}

static esp_err_t initialize_geometry(void)
{
    if (s_map_ready) return ESP_OK;
    for (size_t i=0;i<HC_LED_PIXEL_COUNT;++i) {
        hc_led_geometry_point_t p;
        esp_err_t err=hc_led_geometry_get_position(i,&p);
        if (err!=ESP_OK) return err;
        if (p.x10>F_WIDTH10 || p.y10<F_MIN_Y10 || p.y10>F_MIN_Y10+F_HEIGHT10)
            return ESP_ERR_INVALID_STATE;
        s_map[i]=(fire_point_t){
            (uint16_t)(((uint32_t)p.x10*F_XMAX+F_WIDTH10/2U)/F_WIDTH10),
            (uint16_t)(((uint32_t)(p.y10-F_MIN_Y10)*F_YMAX+F_HEIGHT10/2U)/F_HEIGHT10),
        };
    }
    s_map_ready=true;
    return ESP_OK;
}

static esp_err_t activate(int32_t value,int64_t elapsed_us)
{
    if (value<0 || value>34 || elapsed_us!=0) return ESP_ERR_INVALID_ARG;
    esp_err_t err=initialize_geometry();
    if (err!=ESP_OK) return err;
    memset(s_heat,0,sizeof(s_heat));
    memset(s_particles,0,sizeof(s_particles));
    s_current=0;
    s_tick=0;
    s_last_elapsed=0;
    s_rng=UINT32_C(0xf17e5eed);
    hc_fx_ramp_reset(&s_ramp,value);
    s_active=true;
    return ESP_OK;
}

/* Signed triangle avoids trig. Range -256..256, continuous at period wrap. */
static int32_t triangle(uint64_t ms,uint32_t period)
{
    uint32_t t=(uint32_t)(ms%period)*1024U/period;
    return t<512U?(int32_t)t-256:768-(int32_t)t;
}

static uint32_t shape_mask(const fire_shape_t *s,int32_t x,int32_t y)
{
    if (!s->weight) return 0;
    int32_t dx=x-s->x, dy=y-s->y;
    if (s->layer==TONGUE || s->layer==JET) dy/=2;
    uint32_t d=hc_fx_distance(dx,dy);
    if (d>=s->radius) return 0;
    return (hc_fx_smooth(256U-d*256U/s->radius)*s->weight+128U)>>8;
}

/* Four wandering fuel tongues, one jet and three hot islands. Source masks
 * also drive diagnostic layers; diffused/advected heat belongs to FIELD. */
static size_t source_shapes(fire_shape_t *out,uint64_t ms,uint32_t level)
{
    uint32_t ign=ignition(ms);
    uint32_t strength=100U+level*156U/F_MAX_LEVEL;
    size_t n=0;
    for (unsigned k=0;k<F_TONGUES;++k) {
        int32_t x=(int32_t)((k*12U+6U)*256U)+triangle(ms+k*467U,2700U+k*370U)*2;
        uint32_t w=(strength*(192U+(uint32_t)(triangle(ms+k*287U,900U+k*133U)+256)/8U)+128U)>>8;
        out[n++]=(fire_shape_t){x,384,1100U,(uint16_t)((w*ign+128U)>>8),TONGUE};
    }
    {
        const uint32_t period=1800U, life=760U;
        uint32_t age=(uint32_t)(ms%period);
        uint32_t rnd=hc_fx_event_hash(ms/period,UINT32_C(0x4a455453));
        uint32_t w=hc_fx_envelope(age,life,120U)*strength/256U;
        if (w) {
            int32_t x=(int32_t)((3U+rnd%(F_W-6U))*256U);
            int32_t y=256+(int32_t)(age*3300U/life);
            out[n++]=(fire_shape_t){x,y,620U,(uint16_t)(w*ign/256U),JET};
        }
    }
    for (unsigned k=0;k<F_ISLANDS;++k) {
        uint32_t period=2000U+k*310U, life=1300U;
        uint64_t clock=ms+k*617U;
        uint32_t age=(uint32_t)(clock%period);
        uint32_t rnd=hc_fx_event_hash(clock/period,UINT32_C(0x49534c44)+k);
        uint32_t w=hc_fx_envelope(age,life,230U)*strength/256U;
        if (!w) continue;
        int32_t x=(int32_t)((3U+rnd%(F_W-6U))*256U)+triangle(clock,1300U);
        int32_t y=1024+(int32_t)(age*2200U/life);
        out[n++]=(fire_shape_t){x,y,(uint16_t)(470U+(rnd>>24)%230U),
                                (uint16_t)(w*ign/256U),ISLAND};
    }
    return n;
}

/* Interpolate the threshold crossing in a column, rather than snapping
 * crown and particle spawn positions to the nearest grid row. */
static uint16_t tip(const uint8_t field[F_H][F_W],unsigned x)
{
    for (int y=(int)F_H-1;y>=0;--y) {
        uint32_t heat=field[y][x];
        if (heat<64U) continue;
        if ((unsigned)y+1U==F_H) return (uint16_t)F_YMAX;
        uint32_t upper=field[y+1][x];
        uint32_t frac=upper<64U?(heat-64U)*256U/(heat-upper):0U;
        return (uint16_t)((unsigned)y*256U+frac);
    }
    return 0;
}

static void inject_shape(uint8_t field[F_H][F_W],const fire_shape_t *s)
{
    if (!s->weight) return;
    int32_t r=s->radius;
    int32_t ry=s->layer==JET||s->layer==TONGUE?2*r:r;
    unsigned lo_x=(unsigned)clamp_coord(s->x-r,F_XMAX)/256U;
    unsigned hi_x=(unsigned)clamp_coord(s->x+r,F_XMAX)/256U;
    unsigned lo_y=(unsigned)clamp_coord(s->y-ry,F_YMAX)/256U;
    unsigned hi_y=(unsigned)clamp_coord(s->y+ry,F_YMAX)/256U;
    for (unsigned y=lo_y;y<=hi_y;++y) {
        for (unsigned x=lo_x;x<=hi_x;++x) {
            uint32_t w=shape_mask(s,(int32_t)(x*256U),(int32_t)(y*256U));
            if (!w) continue;
            uint32_t heat=field[y][x]+(w*100U+128U)/256U;
            field[y][x]=(uint8_t)hc_fx_min(heat,255U);
        }
    }
}

/* Fixed slots; every update is bounded. Birth position follows the current
 * crown; motion and fade are evaluated by real elapsed time when rendered. */
static void spawn_particles(uint64_t tick,uint32_t level)
{
    uint64_t ms=tick*F_STEP_MS;
    for (unsigned k=0;k<F_PETALS+F_SPARKS;++k) {
        bool spark=k>=F_PETALS;
        unsigned lane=spark?k-F_PETALS:k;
        uint32_t period=(spark?21U:33U)+lane*3U;
        fire_particle_t *p=&s_particles[k];
        if (p->active && ms-p->birth_ms>=p->life_ms) p->active=false;
        if (p->active || (tick+lane*7U)%period!=0U) continue;
        uint32_t rnd=hc_fx_event_hash(tick,UINT32_C(0x50415254)+k);
        uint32_t gate=96U+level*160U/F_MAX_LEVEL;
        if ((rnd&255U)>=gate) continue;
        unsigned x=2U+(rnd>>8)%(F_W-4U);
        uint16_t y=tip(s_heat[s_current],x);
        if (y<512U || y>=F_YMAX) continue;
        *p=(fire_particle_t){
            .birth_ms=ms,.x=(int16_t)(x*256U),.y=(int16_t)y,
            .vx=(int16_t)((int32_t)((rnd>>16)%121U)-60),
            .vy=(int16_t)((spark?100U:55U)+(rnd>>24)%90U),
            .life_ms=(uint16_t)((spark?540U:640U)+((rnd>>16)%300U)),
            .active=true,
        };
    }
}

static void step(uint64_t tick,uint32_t level)
{
    uint64_t ms=tick*F_STEP_MS;
    uint8_t (*current)[F_W]=s_heat[s_current];
    uint8_t (*next)[F_W]=s_heat[1U-s_current];
    fire_shape_t shapes[F_TONGUES+1U+F_ISLANDS];
    size_t n=source_shapes(shapes,ms,level);
    uint32_t ign=ignition(ms);
    int32_t wind=triangle(ms,3100U)/2+triangle(ms+331U,1300U)/4;
    uint32_t up=193U+level*38U/F_MAX_LEVEL;
    for (unsigned y=1;y<F_H;++y) {
        int32_t shift=wind*(int32_t)(y+6U)/20;
        for (unsigned x=0;x<F_W;++x) {
            uint32_t q=(uint32_t)clamp_coord((int32_t)(x*256U)-shift,F_XMAX);
            unsigned sx=q>>8, sx1=hc_fx_min(sx+1U,F_W-1U);
            uint32_t src=hc_fx_lerp(current[y-1U][sx],current[y-1U][sx1],q&255U);
            unsigned left=x?x-1U:0U, right=hc_fx_min(x+1U,F_W-1U);
            unsigned upper=hc_fx_min(y+1U,F_H-1U);
            uint32_t avg=(current[y][x]+current[y][left]+current[y][right]+
                          current[y-1U][x]+current[upper][x])/5U;
            uint32_t adv=hc_fx_lerp(current[y][x],src,up);
            uint32_t diff=hc_fx_lerp(adv,avg,24U);
            uint32_t cool=3U+y*3U/8U+(random32()&3U);
            next[y][x]=(uint8_t)(diff>cool?diff-cool:0U);
        }
    }
    for (unsigned x=0;x<F_W;++x) {
        uint32_t tongue=0;
        for (unsigned k=0;k<F_TONGUES;++k)
            tongue=hc_fx_max(tongue,shape_mask(&shapes[k],(int32_t)(x*256U),0));
        uint32_t fuel=(80U+level*84U/F_MAX_LEVEL+(random32()&31U))*ign/256U;
        fuel=hc_fx_min(fuel+tongue*100U/256U,255U);
        next[0][x]=(uint8_t)hc_fx_lerp(current[0][x],fuel,208U);
    }
    for (size_t i=0;i<n;++i) inject_shape(next,&shapes[i]);
    s_current=1U-s_current;
    spawn_particles(tick,level);
    add(&s_stats.steps,1U);
}

static uint32_t heat_at(const uint8_t field[F_H][F_W],fire_point_t p)
{
    unsigned x=p.x>>8,y=p.y>>8;
    unsigned x1=hc_fx_min(x+1U,F_W-1U),y1=hc_fx_min(y+1U,F_H-1U);
    uint32_t low=hc_fx_lerp(field[y][x],field[y][x1],p.x&255U);
    uint32_t high=hc_fx_lerp(field[y1][x],field[y1][x1],p.x&255U);
    return hc_fx_lerp(low,high,p.y&255U);
}

static size_t particle_shapes(fire_shape_t *out,uint64_t ms)
{
    size_t n=0;
    for (unsigned k=0;k<F_PETALS+F_SPARKS;++k) {
        const fire_particle_t *p=&s_particles[k];
        if (!p->active || ms<p->birth_ms || ms-p->birth_ms>=p->life_ms) continue;
        uint32_t age=(uint32_t)(ms-p->birth_ms);
        bool spark=k>=F_PETALS;
        uint32_t w=hc_fx_envelope(age,p->life_ms,80U);
        int32_t x=p->x+(int32_t)p->vx*(int32_t)age/(int32_t)F_STEP_MS;
        int32_t y=p->y+(int32_t)p->vy*(int32_t)age/(int32_t)F_STEP_MS;
        out[n++]=(fire_shape_t){x,y,(uint16_t)(spark?210U:410U),(uint16_t)w,
                                (uint8_t)(spark?SPARK:PETAL)};
    }
    return n;
}

#if HC_FIRE_LAYER_COLOR_ENABLED || HC_FIRE_SINGLE_LAYER_ENABLED
/* RGB constants stored in normalized GRB order. Visualization does not feed
 * back into the thermal model, particle clocks or global brightness. */
static const uint8_t s_debug[LAYER_COUNT][3]={
    {60,255,0},{255,0,60},{140,0,255},{0,255,0},
    {0,180,255},{110,255,0},{0,80,255},
};
static void color_pixel(uint8_t *grb,const uint32_t m[LAYER_COUNT])
{
#if HC_FIRE_SINGLE_LAYER_ENABLED
    unsigned k=HC_FIRE_SINGLE_LAYER;
#else
    unsigned k=FIELD;
    for (unsigned i=TONGUE;i<LAYER_COUNT;++i)
        if (m[i]>8U && (k==FIELD || m[i]>m[k])) k=i;
#endif
    for (unsigned c=0;c<3U;++c)
        grb[c]=(uint8_t)((s_debug[k][c]*m[k]+128U)>>8);
}
#else
/* Wood-flame palette in normalized GRB. Do not apply a second global
 * brightness or unconditional gamma curve; perceptual tuning is separate. */
static const uint8_t s_palette[9][3]={
    {0,0,0},{0,48,0},{5,120,0},{20,200,0},{60,255,0},
    {120,255,0},{190,255,10},{225,255,65},{248,255,180},
};
static const uint8_t s_overlay[LAYER_COUNT][3]={
    {0,0,0},{88,255,0},{155,255,10},{216,255,70},
    {112,255,6},{140,255,18},{235,255,145},
};
static void color_pixel(uint8_t *grb,const uint32_t m[LAYER_COUNT])
{
    uint32_t h=hc_fx_min(m[FIELD],255U), i=h>>5, w=(h&31U)*8U;
    for (unsigned c=0;c<3U;++c) {
        uint32_t v=hc_fx_lerp(s_palette[i][c],s_palette[i+1U][c],w);
        for (unsigned k=TONGUE;k<LAYER_COUNT;++k) {
            uint32_t overlay=(s_overlay[k][c]*m[k]+128U)>>8;
            v=hc_fx_max(v,overlay);
        }
        grb[c]=(uint8_t)v;
    }
}
#endif

static void render_field(uint8_t *grb,uint64_t ms,uint32_t level)
{
    const uint8_t (*cur)[F_W]=s_heat[s_current],(*prev)[F_W]=s_heat[1U-s_current];
    uint32_t blend=(uint32_t)(ms%F_STEP_MS)*256U/F_STEP_MS;
    uint16_t crown[F_W];
    for (unsigned x=0;x<F_W;++x)
        crown[x]=(uint16_t)hc_fx_lerp(tip(prev,x),tip(cur,x),blend);
    fire_shape_t scene[F_SHAPES];
    size_t n=source_shapes(scene,ms,level);
    n+=particle_shapes(scene+n,ms);
    for (size_t i=0;i<HC_LED_PIXEL_COUNT;++i) {
        fire_point_t p=s_map[i];
        uint32_t h=hc_fx_lerp(heat_at(prev,p),heat_at(cur,p),blend);
        uint32_t m[LAYER_COUNT]={h,0,0,0,0,0,0};
        unsigned x=p.x>>8,x1=hc_fx_min(x+1U,F_W-1U);
        uint32_t top=hc_fx_lerp(crown[x],crown[x1],p.x&255U);
        uint32_t d=hc_fx_abs((int32_t)p.y-(int32_t)top);
        if (top && d<350U)
            m[CROWN]=(hc_fx_smooth(256U-d*256U/350U)*h+128U)>>8;
        for (size_t j=0;j<n;++j) {
            const fire_shape_t *s=&scene[j];
            m[s->layer]=hc_fx_max(m[s->layer],shape_mask(s,p.x,p.y));
        }
        color_pixel(grb+3U*i,m);
    }
}

static esp_err_t render(uint8_t *grb,size_t count,const int32_t *values,
                        size_t n,int64_t elapsed_us)
{
    if (!grb || count!=HC_LED_PIXEL_COUNT || !values || n!=1U ||
        values[0]<0 || values[0]>34 || elapsed_us<0) return ESP_ERR_INVALID_ARG;
    if (!s_active) return ESP_ERR_INVALID_STATE;
    if (elapsed_us<s_last_elapsed) return ESP_ERR_INVALID_ARG;
    uint64_t ms=(uint64_t)elapsed_us/1000U, target=ms/F_STEP_MS;
    uint64_t due=target-s_tick;
    if (due>F_CATCHUP) {
        add(&s_stats.dropped_steps,due-F_CATCHUP);
        add(&s_stats.catchup_limit_hits,1U);
        s_tick=target-F_CATCHUP;
    }
    /* Deliberately discard the overdue steps; never unbounded replay.
     * Each admitted step samples the same fixed-origin parameter ramp. */
    while (s_tick<target) {
        ++s_tick;
        step(s_tick,hc_fx_level(&s_ramp,s_tick*F_STEP_MS));
    }
    render_field(grb,ms,hc_fx_level(&s_ramp,ms));
    hc_fx_retarget(&s_ramp,ms,values[0]);
    s_last_elapsed=elapsed_us;
    return ESP_OK;
}

const hc_animation_descriptor_t hc_animation_fire_simulation={
    .id=HC_ANIMATION_FIRE_SIMULATION,.name="Fire Simulation",
    .parameters=&s_parameter,.parameter_count=1U,
    .primary_parameter_id=HC_ANIMATION_PARAMETER_FIRE_INTENSITY,
    .frame_interval_us=33333U,.render=render,.activate=activate,
    .full_frame_snapshot=true,
};
#endif
