#ifndef HC_COMMANDS_H
#define HC_COMMANDS_H

#include <stdbool.h>
#include <stdint.h>

#include "hc_types.h"

typedef struct {
    uint32_t accepted;
    uint32_t rejection_busy;
    uint32_t rejected_infrastructure;
    uint32_t approximate_high_water;
} hc_command_stats_t;

bool hc_commands_init(void);
hc_command_result_t hc_commands_submit(const hc_command_t *command);
bool hc_commands_receive(hc_command_t *command);
bool hc_commands_get_stats(hc_command_stats_t *copy);

#endif
