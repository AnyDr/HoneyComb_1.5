#pragma once
#include "hc_led_frame.h"
#include <stdbool.h>

/* Render-private full-frame bank. Existing slot metadata owns validity.
 * Roles always refer to different buffers. IDs additionally bind a stored
 * frame to the same READY / IN_FLIGHT / CONFIRMED transport metadata.
 * Stage is allowed only after the previous READY slot has been discarded.
 * Only a matching authorized successful DMA return may call confirm. */
typedef struct {
    hc_led_frame_t frames[3];
    uint64_t ids[3];
    uint8_t ready, inflight, confirmed;
} hc_frozen_frames_t;
_Static_assert(sizeof(((hc_frozen_frames_t *)0)->frames)==7992U,
               "Three normalized frame copies");

static inline void hc_frozen_frames_init(hc_frozen_frames_t *s)
{
    s->ready=0; s->inflight=1; s->confirmed=2;
    s->ids[0]=s->ids[1]=s->ids[2]=0;
}
static inline void hc_frozen_frames_stage(hc_frozen_frames_t *s,
                                          const hc_led_frame_t *frame,uint64_t id)
{
    s->frames[s->ready]=*frame;
    s->ids[s->ready]=id;
}
static inline bool hc_frozen_frames_ready_matches(const hc_frozen_frames_t *s,uint64_t id)
{
    return id!=0U && s->ids[s->ready]==id;
}
/* Call on submit success or uncertain transport ownership, not on discard.
 * No frame copies during either role exchange. */
static inline void hc_frozen_frames_submit(hc_frozen_frames_t *s)
{
    uint8_t tmp=s->inflight; s->inflight=s->ready; s->ready=tmp;
}
static inline bool hc_frozen_frames_confirm(hc_frozen_frames_t *s,uint64_t id)
{
    if (!id || s->ids[s->inflight]!=id) return false;
    uint8_t tmp=s->confirmed; s->confirmed=s->inflight; s->inflight=tmp;
    return true;
}
static inline const hc_led_frame_t *hc_frozen_frames_get(const hc_frozen_frames_t *s,uint64_t id)
{
    return id && s->ids[s->confirmed]==id ? &s->frames[s->confirmed] : NULL;
}
