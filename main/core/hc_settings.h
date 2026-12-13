#ifndef HC_SETTINGS_H
#define HC_SETTINGS_H

#include "hc_types.h"
#include "animation_registry.h"

/* Control-owned RAM, one parameter per selectable descriptor in V1.5.
 * A candidate is a short value copy; never publish an uncommitted setting. */
typedef struct {
    uint8_t count, selected, brightness;
    int32_t values[HC_ANIMATION_REGISTRY_CAPACITY];
} hc_settings_t;

bool hc_settings_init(hc_settings_t *settings);
bool hc_settings_current(const hc_settings_t *settings,
    const hc_animation_descriptor_t **descriptor, int32_t *value);

/* ACCEPTED is an internal proposal, not a terminal command result.
 * On ACCEPTED the caller must publish the Render Request before committing.
 * Errors and NO_CHANGE leave candidate unchanged; limit is valid only for
 * ACCEPTED/NO_CHANGE. Power, epoch, TTL and readiness are Control's guards. */
hc_command_result_t hc_settings_propose(const hc_settings_t *current,
    const hc_command_t *command, hc_settings_t *candidate, bool *limit);

#endif
