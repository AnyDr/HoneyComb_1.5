#ifndef HC_TYPES_H
#define HC_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef enum {
    HC_TASK_SAFETY = 0,
    HC_TASK_CONTROL,
    HC_TASK_TELEMETRY,
    HC_TASK_INPUT,
    HC_TASK_MONITOR,
    HC_TASK_RENDER,
    HC_TASK_COUNT
} hc_task_id_t;

typedef enum {
    HC_STARTUP_IDLE = 0,
    HC_STARTUP_CREATED,
    HC_STARTUP_ACKNOWLEDGED,
    HC_STARTUP_RELEASED,
    HC_STARTUP_OPERATIONAL,
    HC_STARTUP_ABORTED,
    HC_STARTUP_OPTIONAL_FAILED,
    HC_STARTUP_PREPARED,
    HC_STARTUP_DISABLED,
    HC_STARTUP_TIMEOUT,
    HC_STARTUP_CREATION_FAILED
} hc_startup_status_t;

typedef enum {
    HC_SUBSYSTEM_UNIMPLEMENTED = 0,
    HC_SUBSYSTEM_NOT_INITIALIZED,
    HC_SUBSYSTEM_INITIALIZING,
    HC_SUBSYSTEM_READY,
    HC_SUBSYSTEM_DEGRADED,
    HC_SUBSYSTEM_FAILED,
    HC_SUBSYSTEM_TIMEOUT,
    HC_SUBSYSTEM_DISABLED
} hc_subsystem_status_t;

/* Index 0 is reserved for foundation task notifications. Bits are wake-up
 * hints; queues and the emergency latch remain authoritative. */
#define HC_NOTIFY_INDEX           0U
#define HC_NOTIFY_CONTROL_COMMAND (1U << 0)
#define HC_NOTIFY_CONTROL_EMERGENCY (1U << 1)
#define HC_NOTIFY_RENDER_STATE    (1U << 2)

typedef enum {
    HC_COMMAND_SOURCE_EC11 = 0,
    HC_COMMAND_SOURCE_VC02,
    HC_COMMAND_SOURCE_ESPNOW,
    HC_COMMAND_SOURCE_UNKNOWN
} hc_command_source_t;

typedef enum {
    HC_COMMAND_OP_NONE = 0,
    HC_COMMAND_OP_UNSUPPORTED
} hc_command_operation_t;

typedef enum {
    HC_COMMAND_RESULT_ACCEPTED = 0,
    HC_COMMAND_RESULT_EXECUTED,
    HC_COMMAND_RESULT_BUSY,
    HC_COMMAND_RESULT_REJECTED,
    HC_COMMAND_RESULT_SAFETY_BLOCKED,
    HC_COMMAND_RESULT_UNSUPPORTED
} hc_command_result_t;

typedef enum {
    HC_EMERGENCY_NONE = 0,
    HC_EMERGENCY_UNIMPLEMENTED
} hc_emergency_reason_t;

typedef struct {
    hc_command_source_t source;
    uint32_t identifier;
    hc_command_operation_t operation;
    int32_t parameter;
    int64_t timestamp_us;
} hc_command_t;

typedef struct {
    uint32_t revision;
    int64_t timestamp_us;
    bool valid;
    bool tx_permission;
    hc_subsystem_status_t renderer_status;
    hc_subsystem_status_t transport_status;
} hc_render_state_t;

typedef struct {
    uint32_t revision;
    int64_t timestamp_us;
    bool valid;
    hc_subsystem_status_t control_status;
    hc_subsystem_status_t power_status;
    bool standby;
} hc_control_state_t;

typedef struct {
    int64_t timestamp_us;
    int64_t current_timestamp_us;
    int64_t temperature_timestamp_us;
    bool current_valid;
    bool temperature_valid;
    float current_a;
    float temperature_c;
    hc_subsystem_status_t telemetry_status;
} hc_telemetry_snapshot_t;

typedef struct {
    int64_t timestamp_us;
    uint32_t revision;
    bool emergency_latched;
    hc_emergency_reason_t reason;
    hc_subsystem_status_t safety_status;
} hc_safety_snapshot_t;

typedef struct {
    int64_t timestamp_us;
    uint32_t foundation_revision;
    bool led_activation_allowed;
    bool gpio_inactive_commands_confirmed;
    hc_subsystem_status_t monitor_status;
    hc_subsystem_status_t foundation_status;
} hc_system_snapshot_t;

#endif
