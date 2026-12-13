#pragma once

#include <stdint.h>
#include <stddef.h>
#include "board_config.h"

/* Q8 weights are 0..256. All products below have bounded 32-bit operands.
 * A retarget starts from the current ramp position, not a frame-count filter. */
typedef struct {
    uint64_t origin_ms;
    uint32_t from_q8, to_q8, phase;
} hc_fx_ramp_t;

static inline uint32_t hc_fx_min(uint32_t a, uint32_t b) { return a < b ? a : b; }
static inline uint32_t hc_fx_max(uint32_t a, uint32_t b) { return a > b ? a : b; }
static inline uint32_t hc_fx_abs(int32_t v) { return v < 0 ? (uint32_t)(-(int64_t)v) : (uint32_t)v; }
static inline uint32_t hc_fx_lerp(uint32_t a, uint32_t b, uint32_t w)
{
    return (a * (256U - w) + b * w + 128U) >> 8;
}
static inline uint32_t hc_fx_smooth(uint32_t w)
{
    w = hc_fx_min(w, 256U);
    return (w*w*(768U - 2U*w) + 32768U) >> 16;
}
static inline uint32_t hc_fx_hash(uint32_t x)
{
    x ^= x >> 16; x *= UINT32_C(0x7feb352d);
    x ^= x >> 15; x *= UINT32_C(0x846ca68b);
    return x ^ (x >> 16);
}
static inline uint32_t hc_fx_event_hash(uint64_t index, uint32_t salt)
{
    return hc_fx_hash((uint32_t)index ^ hc_fx_hash((uint32_t)(index >> 32) ^ salt));
}
static inline void hc_fx_ramp_reset(hc_fx_ramp_t *r, int32_t value)
{
    *r = (hc_fx_ramp_t){.from_q8 = (uint32_t)value*256U, .to_q8 = (uint32_t)value*256U};
}
static inline uint32_t hc_fx_level(const hc_fx_ramp_t *r, uint64_t now_ms)
{
    uint64_t dt = now_ms >= r->origin_ms ? now_ms - r->origin_ms : 0U;
    if (dt >= 500U) return r->to_q8;
    return hc_fx_lerp(r->from_q8, r->to_q8, (uint32_t)dt*256U/500U);
}
/* Integrated phase in Q32 turns. Unsigned modulo wrap is intentional.
 * Use fixed ramp origin: inserting render calls does not change phase.
 * 500 ms trapezoid integral is bounded; long steady interval modulo 2^32. */
static inline uint32_t hc_fx_phase(const hc_fx_ramp_t *r, uint64_t now_ms)
{
    uint64_t dt = now_ms >= r->origin_ms ? now_ms - r->origin_ms : 0U;
    uint32_t t = dt >= 500U ? 500U : (uint32_t)dt;
    int64_t delta = (int64_t)r->to_q8 - r->from_q8;
    int64_t area = (int64_t)r->from_q8*t + delta*t*t/1000;
    uint32_t integral = (uint32_t)area + r->to_q8*(uint32_t)(dt-t);
    return r->phase + UINT32_C(180000)*(uint32_t)dt + integral*128U;
}
static inline void hc_fx_retarget(hc_fx_ramp_t *r, uint64_t now_ms, int32_t value)
{
    uint32_t next = (uint32_t)value*256U;
    if (next != r->to_q8) {
        uint32_t level = hc_fx_level(r, now_ms), phase = hc_fx_phase(r, now_ms);
        *r = (hc_fx_ramp_t){.origin_ms=now_ms,.from_q8=level,.to_q8=next,.phase=phase};
    }
}
/* Continuous density: extra streams fade in/out instead of popping at a step. */
static inline uint32_t hc_fx_gate(uint32_t count_q8, uint32_t lane)
{
    uint32_t start = lane*256U;
    return count_q8 <= start ? 0U : hc_fx_min(count_q8-start,256U);
}
static inline uint32_t hc_fx_envelope(uint32_t age, uint32_t life, uint32_t attack)
{
    if (age >= life) return 0;
    if (age < attack) return hc_fx_smooth(age*256U/attack);
    return hc_fx_smooth((life-age)*256U/(life-attack));
}
static inline uint32_t hc_fx_distance(int32_t dx, int32_t dy)
{
    uint32_t x = hc_fx_abs(dx), y = hc_fx_abs(dy);
    return hc_fx_max(x,y) + (hc_fx_min(x,y)>>1);
}
static inline void hc_fx_hue(uint16_t hue, uint8_t v, uint8_t *grb)
{
    uint32_t scaled = (uint32_t)hue*6U;
    uint8_t up = (uint8_t)(((scaled & 65535U)*v+32768U)>>16);
    uint8_t down = (uint8_t)(v-up);
    switch (scaled>>16) {
    case 0: grb[0]=up; grb[1]=v; grb[2]=0; break;
    case 1: grb[0]=v; grb[1]=down; grb[2]=0; break;
    case 2: grb[0]=v; grb[1]=0; grb[2]=up; break;
    case 3: grb[0]=down; grb[1]=0; grb[2]=v; break;
    case 4: grb[0]=0; grb[1]=up; grb[2]=v; break;
    default: grb[0]=0; grb[1]=v; grb[2]=down; break;
    }
}
