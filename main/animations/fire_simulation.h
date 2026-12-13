#pragma once
#include "animation_config.h"
#include "animation_registry.h"

#if HC_ENABLE_FIRE_SIMULATION
extern const hc_animation_descriptor_t hc_animation_fire_simulation;

typedef struct {
    uint64_t steps, dropped_steps, catchup_limit_hits;
} hc_fire_simulation_stats_t;
/* Render owner only; lifetime counters persist across effect activations. */
void hc_fire_simulation_get_stats(hc_fire_simulation_stats_t *out);
#endif
