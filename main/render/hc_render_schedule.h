#ifndef HC_RENDER_SCHEDULE_H
#define HC_RENDER_SCHEDULE_H

#include <stdbool.h>
#include <stdint.h>

/* A period of zero is dirty-only; 33333 denotes the exact 30 FPS cadence.
 * Longer descriptor intervals use integer microseconds. No wall clock. */
#define HC_RENDER_30FPS_PERIOD_US 33333U
#define HC_RENDER_PROGRESS_CHECK_US 50000U
#define HC_RENDER_PREPARE_LEAD_US 9000U /* overlap the next frame with current TX */

typedef struct {
    bool active;
    uint32_t period_us;
    uint64_t epoch_us, next_slot;
} hc_render_schedule_t;

bool hc_render_schedule_set(hc_render_schedule_t *s, uint32_t period_us,
                            uint64_t now_us, bool restart);
/* Returns the newest due slot once; older slots are skipped in O(1). */
bool hc_render_schedule_take(hc_render_schedule_t *s, uint64_t now_us,
                             uint64_t *due_us, uint64_t *missed);
/* UINT64_MAX means no scheduled frame. */
uint64_t hc_render_schedule_next(const hc_render_schedule_t *s);

/* FPS from successful completion count and native snapshot timestamps. */
bool hc_render_rate_milli(uint64_t previous_count, uint64_t previous_us,
                          uint64_t count, uint64_t timestamp_us, uint32_t *fps_milli);

#endif
