#ifndef HC_LED_RENDER_H
#define HC_LED_RENDER_H

#include <stdbool.h>
#include "esp_err.h"
#include "hc_types.h"
#include "hc_led_frame.h"

/* Render-owned frame source. No external task may call the scheduler or retain
 * the framebuffer pointer. The source fills normalized GRB, never applies brightness. */
typedef esp_err_t (*hc_render_source_t)(hc_led_frame_t *frame, uint64_t elapsed_us,
                                       const hc_frame_metadata_t *metadata);
typedef struct {
    hc_frame_metadata_t metadata;
    uint32_t period_us; /* 0 dirty-only, 33333 exact 30 FPS, longer integer interval */
    uint8_t brightness;
    bool restart_effect;
    hc_render_source_t source; /* Legacy diagnostics; NULL for production requests. */
    hc_render_request_kind_t request_kind;
    int64_t transition_started_us;
} hc_render_job_t;

esp_err_t hc_led_render_prepare(void);
void hc_led_render_abort(void);
/* Render task only, after RELEASE; no producer or grant in normal foundation. */
esp_err_t hc_led_render_request(const hc_render_job_t *job);
/* Service ownership and scheduling; return whether DMA ownership is retained. */
bool hc_led_render_service(void);
/* Arm the one-shot wake at the earliest frame/TX/heartbeat deadline. */
bool hc_led_render_arm_wake(void);

#endif
