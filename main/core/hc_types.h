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
#define HC_NOTIFY_RENDER_TX_DONE  (1U << 3)
#define HC_NOTIFY_RENDER_REVOKE   (1U << 4)
#define HC_NOTIFY_SAFETY_RENDER_FAULT (1U << 5)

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
    HC_EMERGENCY_UNIMPLEMENTED,
    HC_EMERGENCY_RENDER_FAULT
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

/* Diagnostics are copy-based values, not handles or mutable pointers. */
typedef struct {
    uint32_t total_bytes;
    uint32_t free_bytes;
    uint32_t minimum_free_bytes;
    uint32_t largest_free_block;
    uint32_t allocated_blocks;
    uint32_t free_blocks;
} hc_monitor_heap_t;

typedef struct {
    bool valid;
    hc_monitor_heap_t internal_before, internal_after;
    hc_monitor_heap_t dma_before, dma_after;
} hc_monitor_init_memory_t;

typedef enum {
    HC_STACK_UNKNOWN = 0,
    HC_STACK_NORMAL,
    HC_STACK_WARNING,
    HC_STACK_CRITICAL
} hc_stack_status_t;

typedef struct {
    bool registry_valid;
    bool runtime_valid;
    bool operational;
    uint8_t configured_core;
    uint8_t configured_priority;
    int32_t affinity;
    uint32_t priority;
    uint32_t stack_bytes;
    uint32_t stack_hwm_bytes;
    eTaskState task_state;
    hc_startup_status_t startup_status;
    hc_subsystem_status_t subsystem_status;
    hc_stack_status_t stack_status;
} hc_monitor_task_t;

typedef struct {
    bool valid;
    uint16_t load_permille; /* 0..1000 = 0.0..100.0 percent */
    uint64_t interval_us;
} hc_monitor_cpu_t;

typedef struct {
    bool valid;
    uint64_t sample_count;
    uint64_t missed_samples;
    uint64_t publication_errors;
    uint64_t sample_interval_us;
    uint64_t collection_us;
    uint64_t max_collection_us;
    bool previous_report_valid;
    uint64_t previous_report_us;
    uint64_t max_report_us;
    uint64_t uptime_us;
    int32_t reset_reason;
    hc_monitor_cpu_t cpu[2];
    hc_monitor_heap_t internal_heap, dma_heap;
    hc_monitor_task_t tasks[HC_TASK_COUNT];
    bool commands_valid;
    uint32_t queue_occupancy, queue_high_water;
    uint32_t commands_accepted, commands_busy, commands_rejected;
    uint32_t completed_unsupported, completed_safety_blocked;
    bool control_valid, render_valid, telemetry_valid, safety_valid, emergency_valid;
    bool standby, render_tx_permission, emergency_latched;
    bool current_valid, temperature_valid;
    uint64_t current_age_us, temperature_age_us;
    float current_a, temperature_c;
    hc_emergency_reason_t emergency_reason;
    hc_subsystem_status_t control_status, power_status, renderer_status, transport_status;
    hc_subsystem_status_t telemetry_status, safety_status, communication_status;
    /* Render performance and network statistics are unavailable in M02.D. */
    bool render_metrics_valid, communication_metrics_valid;
} hc_monitor_metrics_t;

typedef struct {
    int64_t timestamp_us;
    uint32_t foundation_revision;
    bool led_activation_allowed;
    bool gpio_inactive_commands_confirmed;
    hc_subsystem_status_t monitor_status;
    hc_subsystem_status_t foundation_status;
    hc_monitor_init_memory_t init_memory;
    hc_monitor_metrics_t monitor;
} hc_system_snapshot_t;

#endif
