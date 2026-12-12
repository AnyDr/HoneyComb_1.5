#include "hc_render_schedule.h"
#include <stddef.h>

static uint64_t offset_us(uint32_t period, uint64_t slot)
{
    if (period == HC_RENDER_30FPS_PERIOD_US) {
        const uint64_t seconds = slot / 30U;
        const uint64_t fraction = (slot % 30U) * 1000000U / 30U;
        if (seconds > (UINT64_MAX - fraction) / 1000000U) return UINT64_MAX;
        return seconds * 1000000U + fraction;
    }
    if (period == 0U) return slot == 0U ? 0U : UINT64_MAX;
    return slot > UINT64_MAX / period ? UINT64_MAX : slot * period;
}

uint64_t hc_render_schedule_next(const hc_render_schedule_t *s)
{
    if (!s || !s->active) return UINT64_MAX;
    const uint64_t offset = offset_us(s->period_us, s->next_slot);
    return offset >= UINT64_MAX - s->epoch_us ? UINT64_MAX : s->epoch_us + offset;
}

bool hc_render_schedule_set(hc_render_schedule_t *s, uint32_t period_us,
                            uint64_t now_us, bool restart)
{
    if (!s || now_us > INT64_MAX || (period_us != 0U && period_us < HC_RENDER_30FPS_PERIOD_US)) return false;
    if (!s->active || restart || period_us == 0U || s->period_us != period_us) {
        *s = (hc_render_schedule_t){.active = true, .period_us = period_us, .epoch_us = now_us};
    }
    return true;
}

bool hc_render_schedule_take(hc_render_schedule_t *s, uint64_t now_us,
                             uint64_t *due_us, uint64_t *missed)
{
    if (!s || !due_us || !missed || now_us > INT64_MAX || hc_render_schedule_next(s) > now_us) return false;
    const uint64_t elapsed = now_us - s->epoch_us;
    uint64_t slot = 0;
    if (s->period_us == HC_RENDER_30FPS_PERIOD_US) {
        /* floor(n * 1e6 / 30) <= elapsed. Decompose before multiplying. */
        slot = (elapsed / 1000000U) * 30U + ((elapsed % 1000000U + 1U) * 30U - 1U) / 1000000U;
    } else if (s->period_us != 0U) {
        slot = elapsed / s->period_us;
    }
    *due_us = s->epoch_us + offset_us(s->period_us, slot);
    *missed = slot - s->next_slot;
    s->next_slot = slot + 1U;
    if (s->period_us == 0U) s->active = false;
    return true;
}

bool hc_render_rate_milli(uint64_t previous_count, uint64_t previous_us,
                          uint64_t count, uint64_t timestamp_us, uint32_t *fps_milli)
{
    if (!fps_milli || count < previous_count || count == UINT64_MAX || timestamp_us <= previous_us) return false;
    const uint64_t delta = count - previous_count;
    if (delta > UINT64_MAX / 1000000000U) return false;
    const uint64_t rate = delta * 1000000000U / (timestamp_us - previous_us);
    if (rate > UINT32_MAX) return false;
    *fps_milli = (uint32_t)rate;
    return true;
}
