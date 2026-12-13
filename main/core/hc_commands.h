#ifndef HC_COMMANDS_H
#define HC_COMMANDS_H

#include <stdbool.h>
#include <stdint.h>

#include "hc_types.h"

typedef struct {
    bool valid;
    hc_command_source_t source;
    uint32_t identifier;
    uint64_t device_id, session_id;
    hc_command_operation_t operation;
    hc_command_result_t result;
    int64_t timestamp_us;
} hc_command_completion_t;

typedef struct {
    uint32_t accepted;
    uint32_t rejection_busy;
    uint32_t rejected_infrastructure;
    uint32_t approximate_high_water;
    uint32_t occupancy;
    uint32_t completed_unsupported;
    uint32_t completed_safety_blocked;
    uint32_t completions[HC_COMMAND_RESULT_COUNT];
    uint32_t admission_rejected[HC_COMMAND_RESULT_COUNT];
    /* Latest completion only, not a per-command ACK queue. */
    hc_command_completion_t last_completion;
} hc_command_stats_t;

bool hc_commands_init(void);
hc_command_result_t hc_commands_submit(const hc_command_t *command);
bool hc_commands_receive(hc_command_t *command);
/* Control only. One final disposition per dequeued command (or completed transition). */
bool hc_commands_record_completion(const hc_command_t *command,
                                   hc_command_result_t result);
bool hc_commands_get_stats(hc_command_stats_t *copy);

#endif
