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
    HC_TASK_COMMUNICATION,
    HC_TASK_COUNT
} hc_task_id_t;

/* Owner-written progress, independent of optional Monitor/logging. */
typedef struct {
    int64_t timestamp_us;
    uint32_t count, max_interval_us, late_intervals;
    int32_t wdt_error;
    bool valid, wdt_required, wdt_attempted, wdt_registered;
} hc_task_progress_t;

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
#define HC_NOTIFY_RENDER_TIMER    (1U << 6)
#define HC_NOTIFY_RENDER_ACK      (1U << 7)
#define HC_NOTIFY_CONTROL_RENDER_COMPLETION (1U << 8)
#define HC_NOTIFY_SAFETY_TELEMETRY (1U << 9)
#define HC_NOTIFY_SAFETY_POWER_FAULT (1U << 10)
#define HC_NOTIFY_SAFETY_SHUTDOWN (1U << 11)
#define HC_NOTIFY_SAFETY_RECOVERY (1U << 12)
#define HC_NOTIFY_CONTROL_RECOVERY (1U << 13)
#define HC_NOTIFY_INPUT_EMERGENCY (1U << 14)
#define HC_NOTIFY_INPUT_FEEDBACK (1U << 15)

typedef enum {
    HC_FEEDBACK_NONE = 0, HC_FEEDBACK_ROTATION, HC_FEEDBACK_LIMIT,
    HC_FEEDBACK_ACTIVE, HC_FEEDBACK_STANDBY
} hc_feedback_event_t;

typedef struct {
    hc_feedback_event_t event;
    uint64_t epoch;
} hc_input_feedback_t;

typedef enum {
    HC_COMMAND_SOURCE_EC11 = 0,
    HC_COMMAND_SOURCE_VC02,
    HC_COMMAND_SOURCE_ESPNOW,
    HC_COMMAND_SOURCE_UNKNOWN
} hc_command_source_t;

/* Internal operation IDs, not network wire encodings. */
typedef enum {
    HC_COMMAND_OP_NONE = 0,
    HC_COMMAND_OP_POWER_TOGGLE = 1,
    HC_COMMAND_OP_ADJUST_BRIGHTNESS = 2,
    HC_COMMAND_OP_POWER_ON = 3,
    HC_COMMAND_OP_POWER_OFF = 4,
    HC_COMMAND_OP_SELECT_ANIMATION = 5,
    HC_COMMAND_OP_NEXT_ANIMATION = 6,
    HC_COMMAND_OP_PREVIOUS_ANIMATION = 7,
    HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER = 8,
    HC_COMMAND_OP_SET_ANIMATION_PARAMETER = 9,
    HC_COMMAND_OP_SET_BRIGHTNESS = 10,
    HC_COMMAND_OP_STEP_BRIGHTNESS = 11,
    HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER = 12,
    HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT = 13,
    HC_COMMAND_OP_OTA_START = 14
} hc_command_operation_t;

typedef enum {
    HC_COMMAND_RESULT_ACCEPTED = 0,
    HC_COMMAND_RESULT_EXECUTED,
    HC_COMMAND_RESULT_BUSY,
    HC_COMMAND_RESULT_REJECTED, /* Reserved foundation value; not emitted. */
    HC_COMMAND_RESULT_SAFETY_BLOCKED,
    HC_COMMAND_RESULT_UNSUPPORTED,
    HC_COMMAND_RESULT_NO_CHANGE,
    HC_COMMAND_RESULT_NOT_READY,
    HC_COMMAND_RESULT_INVALID_ARGUMENT,
    HC_COMMAND_RESULT_INVALID_STATE,
    HC_COMMAND_RESULT_EXPIRED,
    HC_COMMAND_RESULT_FAULT_BLOCKED,
    HC_COMMAND_RESULT_INTERRUPTED,
    HC_COMMAND_RESULT_FAILED,
    HC_COMMAND_RESULT_COUNT
} hc_command_result_t;

typedef enum {
    HC_COMMAND_LIMIT_MIN = 0,
    HC_COMMAND_LIMIT_MAX
} hc_command_limit_t;

typedef enum {
    HC_COMMAND_ORIGIN_UNKNOWN = 0,
    HC_COMMAND_ORIGIN_MANUAL,
    HC_COMMAND_ORIGIN_AUTOMATION
} hc_command_origin_t;

typedef enum {
    HC_EMERGENCY_NONE = 0,
    HC_EMERGENCY_UNIMPLEMENTED,
    HC_EMERGENCY_RENDER_FAULT,
    HC_EMERGENCY_OVERCURRENT,
    HC_EMERGENCY_OVERTEMPERATURE,
    HC_EMERGENCY_POWER_FAULT,
    HC_EMERGENCY_TASK_PROGRESS,
    HC_EMERGENCY_REASON_COUNT
} hc_emergency_reason_t;

typedef struct {
    hc_command_source_t source;
    uint64_t device_id, session_id;
    uint32_t identifier;
    hc_command_operation_t operation;
    hc_command_origin_t origin; /* Trusted ingress metadata; never authorizes recovery here. */
    union {
        int32_t raw; /* Validate SET before narrowing to uint8_t; signed delta/steps. */
        uint16_t animation_id;
        struct {
            uint16_t animation_id, parameter_id;
            int32_t value; /* Absolute value or relative grid steps, by operation. */
        } parameter;
        hc_command_limit_t limit;
    } args;
    /* At local ingress: observed event time (EC11 gesture start for toggle,
     * VC-02 valid frame receipt) and observed emergency epoch. Admission
     * validates these, then replaces them with authoritative receipt time/epoch.
     * Network-supplied values are never trusted. */
    int64_t timestamp_us;
    uint32_t emergency_generation;
    /* Advances on both a trip and successful final recovery. Commands
     * observed/queued in the latched epoch cannot execute after recovery. */
    uint64_t admission_epoch;
    /* Communication-only one-shot qualification; zero for ordinary/local commands.
     * Revision survives FIFO and all pre-commit Recovery checks. */
    uint64_t recovery_incident_revision, recovery_permit_deadline_us;
} hc_command_t;

/* Input-owned diagnostic record, copied through the existing registry lock.
 * Interface availability is not proof of physical device presence. */
typedef struct {
    bool valid, encoder_available, voice_available, buzzer_available;
    bool alarm_active, voice_frame_seen, last_admission_valid;
    bool alarm_event_valid;
    int64_t alarm_event_us;
    uint8_t mode, voice_last_id;
    int64_t timestamp_us, voice_last_frame_us;
    uint32_t steps, invalid_transitions, dropped_events, button_events;
    uint32_t voice_valid, voice_invalid, voice_unknown, voice_errors, voice_flushes;
    uint32_t local_accepted, local_rejected, voice_accepted, voice_rejected;
    uint32_t feedback_taken, feedback_accepted, feedback_rejected, feedback_dropped;
    uint32_t last_identifier, voice_last_identifier;
    hc_command_result_t last_admission, voice_last_admission;
    bool voice_last_admission_valid;
    int32_t encoder_error, voice_error, buzzer_error;
} hc_input_metrics_t;


typedef enum {
    HC_RENDER_REQUEST_NONE = 0, HC_RENDER_REQUEST_USER, HC_RENDER_REQUEST_ON,
    HC_RENDER_REQUEST_DRAIN, HC_RENDER_REQUEST_OFF, HC_RENDER_REQUEST_BLACK
} hc_render_request_kind_t;

/* Copied Control request. The mailbox never grants TX; the independent
 * admission arbiter remains authoritative. NONE is the bootstrap view. */
typedef struct {
    uint32_t revision;
    int64_t timestamp_us;
    bool valid;
    bool tx_permission;
    hc_subsystem_status_t renderer_status;
    hc_subsystem_status_t transport_status;
    hc_render_request_kind_t request_kind;
    uint64_t request_revision, settings_revision, power_revision, activation_revision;
    uint32_t emergency_generation;
    uint16_t animation_id;
    int32_t parameter;
    uint8_t brightness;
    bool mandatory;
} hc_render_state_t;

/* Control supplies confirmed context, not a reconstruction from Render or GPIO.
 * Revisions are monotonic within a boot; power_context_revision includes phases. */
typedef enum {
    HC_CONTEXT_UNKNOWN = 0, HC_CONTEXT_BOOT, HC_CONTEXT_STANDBY,
    HC_CONTEXT_STARTING, HC_CONTEXT_ACTIVE, HC_CONTEXT_STOPPING,
    HC_CONTEXT_EMERGENCY, HC_CONTEXT_FAULT
} hc_power_context_state_t;

typedef enum {
    HC_POWER_PHASE_IDLE = 0,
    HC_POWER_PHASE_ON_GATE_GUARD,
    HC_POWER_PHASE_ON_OE_GUARD,
    HC_POWER_PHASE_ON_VISUAL,
    HC_POWER_PHASE_ON_USER_ENDPOINT,
    HC_POWER_PHASE_OFF_DRAIN,
    HC_POWER_PHASE_OFF_VISUAL,
    HC_POWER_PHASE_OFF_BLACK_ENDPOINT,
    HC_POWER_PHASE_OFF_GATE_GUARD
} hc_power_phase_t;

/* Command outcomes, not electrical feedback. */
typedef enum {
    HC_POWER_OUTPUT_UNKNOWN = 0,
    HC_POWER_OUTPUT_LOW,
    HC_POWER_OUTPUT_HIGH
} hc_power_output_t;

#define HC_POWER_BLOCK_RENDER_BACKEND (UINT32_C(1) << 0)
#define HC_POWER_BLOCK_EMERGENCY      (UINT32_C(1) << 1)
#define HC_POWER_BLOCK_OUTPUT_FAULT   (UINT32_C(1) << 2)
#define HC_POWER_BLOCK_TASKS          (UINT32_C(1) << 3)
#define HC_POWER_BLOCK_INPUT          (UINT32_C(1) << 4)
#define HC_POWER_BLOCK_TRANSPORT      (UINT32_C(1) << 5)
#define HC_POWER_FAULT_ADMISSION     (UINT32_C(1) << 0)
#define HC_POWER_FAULT_OE            (UINT32_C(1) << 1)
#define HC_POWER_FAULT_GATE          (UINT32_C(1) << 2)
#define HC_POWER_FAULT_DEADLINE      (UINT32_C(1) << 3)
#define HC_POWER_FAULT_CLOCK         (UINT32_C(1) << 4)
#define HC_POWER_FAULT_LATCH         (UINT32_C(1) << 5)
#define HC_POWER_FAULT_SAFETY_PROGRESS (UINT32_C(1) << 6)
#define HC_POWER_FAULT_CONTROL_PROGRESS (UINT32_C(1) << 7)
#define HC_POWER_FAULT_ENDPOINT       (UINT32_C(1) << 8)
#define HC_POWER_FAULT_PUBLICATION    (UINT32_C(1) << 9)

typedef struct {
    bool valid, complete, already_inactive;
    bool oe_attempted, gate_attempted, oe_retry_attempted;
    uint32_t generation, faults;
    int64_t accepted_us, started_us, oe_command_us, gate_command_us, completed_us;
    int32_t oe_error, gate_error, oe_retry_error;
} hc_shutdown_record_t;

typedef struct {
    hc_power_phase_t phase;
    hc_power_output_t gate, oe;
    uint32_t start_blockers, faults;
    int64_t phase_started_us;
} hc_power_snapshot_t;

typedef struct {
    uint64_t power_context_revision, power_completion_revision;
    uint64_t settings_revision, confirmed_settings_revision;
    int32_t parameter;
    uint16_t effect_id;
    uint8_t brightness;
    hc_power_context_state_t power_state;
    bool valid, presentation_valid, settings_pending;
} hc_measurement_context_t;

typedef enum {
    HC_ACQUISITION_NORMAL = 0, HC_ACQUISITION_ACCELERATED,
    HC_ACQUISITION_RETRY, HC_ACQUISITION_DISABLED
} hc_acquisition_mode_t;

typedef enum {
    HC_SENSOR_INITIALIZING = 0, HC_SENSOR_NOT_SAMPLED, HC_SENSOR_HEALTHY,
    HC_SENSOR_ACQUIRING, HC_SENSOR_ACQUISITION_FAILED, HC_SENSOR_STALE,
    HC_SENSOR_DISABLED, HC_SENSOR_INVALID_TIMESTAMP
} hc_sensor_health_t;

typedef struct {
    hc_sensor_health_t health;
    bool valid, fresh, overdue, usable, initial_grace;
} hc_sensor_quality_t;

#define HC_CURRENT_REQUEST_POWER    (1U << 0)
#define HC_CURRENT_REQUEST_SETTINGS (1U << 1)
#define HC_CURRENT_REQUEST_REFRESH  (1U << 2)

typedef struct {
    uint32_t revision;
    int64_t timestamp_us;
    bool valid;
    hc_subsystem_status_t control_status;
    hc_subsystem_status_t power_status;
    bool standby;
    hc_measurement_context_t measurement_context;
    uint64_t telemetry_refresh_revision; /* Control coalesces explicit refresh requests. */
    bool settings_valid;
    uint8_t desired_brightness;
    uint16_t desired_animation_id;
    int32_t desired_parameter;
    uint64_t desired_settings_revision;
    int64_t desired_settings_timestamp_us;
    uint32_t publication_errors;
    hc_power_snapshot_t power;
} hc_control_state_t;

/* Native completed current batch. Availability, validity and historical
 * success remain distinct; zero is a possible measured value. */
typedef struct {
    uint64_t sequence;
    int64_t started_us, completed_us;
    int64_t current_ua, power_uw;
    int32_t latest_raw, latest_mv, mean_mv, min_mv, max_mv;
    int32_t error;
    uint16_t valid_samples, failed_samples;
    bool available, valid, raw_valid, voltage_valid, statistics_valid;
    bool calibration_available, saturated, negative, extrapolated;
    hc_measurement_context_t start_context, end_context;
    bool context_complete, context_changed, settled;
} hc_current_measurement_t;

typedef struct {
    bool enabled, initialized, calibration_available, acquiring;
    hc_subsystem_status_t status;
    int32_t initialization_error, calibration_error;
    hc_current_measurement_t latest_attempt, last_success;
    hc_sensor_quality_t quality;
    hc_acquisition_mode_t mode;
    bool acceleration_requested;
    uint8_t pending_requests;
    uint32_t coalesced_requests;
} hc_current_channel_t;

typedef enum {
    HC_DS18B20_OK = 0,
    HC_DS18B20_TRANSPORT,
    HC_DS18B20_MISSING,
    HC_DS18B20_STUCK_LOW,
    HC_DS18B20_RESPONSE,
    HC_DS18B20_ROM,
    HC_DS18B20_PARASITE_POWER,
    HC_DS18B20_CRC,
    HC_DS18B20_RESOLUTION,
    HC_DS18B20_CONVERSION,
    HC_DS18B20_RANGE,
} hc_ds18b20_status_t;

typedef struct {
    uint64_t sequence;
    int64_t started_us, sampled_us, completed_us;
    int16_t temperature_q4; /* Signed native 1/16 C, not a failure sentinel. */
    int32_t error;
    hc_ds18b20_status_t sensor_status;
    bool available, valid, sampled_valid;
} hc_temperature_measurement_t;

typedef struct {
    bool enabled, initialized, acquiring;
    hc_subsystem_status_t status;
    int32_t initialization_error;
    hc_temperature_measurement_t latest_attempt, last_success;
    hc_sensor_quality_t quality;
    hc_acquisition_mode_t mode;
    bool acceleration_requested;
} hc_temperature_channel_t;

/* All accumulators retain the exact fractional numerator (denominator in
 * energy_config.h); DC is a sensor-based estimate at nominal voltage. */
typedef struct {
    uint64_t uwh, remainder;
} hc_energy_value_t;

typedef struct {
    hc_energy_value_t session, active, standby, unclassified, psu_loss, ac;
    int64_t release_us;
    uint64_t accounted_us, extrapolated_us, ac_accounted_us;
    uint64_t last_attempt_sequence, intervals_accounted, intervals_skipped;
    uint64_t peak_current_ua, peak_power_uw, psu_loss_uw, ac_power_uw;
    bool initialized, peak_valid, dc_overflow, ac_overflow;
    bool psu_model_qualified, ac_power_valid;
} hc_energy_snapshot_t;

typedef struct {
    uint64_t revision;
    int64_t timestamp_us;
    hc_current_channel_t current;
    hc_temperature_channel_t temperature;
    hc_energy_snapshot_t energy;
    int64_t release_us;
    bool safety_request_valid;
    uint32_t publication_errors, input_read_errors;
    hc_subsystem_status_t telemetry_status;
} hc_telemetry_snapshot_t;

typedef enum {
    HC_PROTECTION_UNAVAILABLE = 0,
    HC_PROTECTION_NORMAL,
    HC_PROTECTION_WARNING,
    HC_PROTECTION_PENDING,
    HC_PROTECTION_CONFIRMED
} hc_protection_condition_t;

typedef struct {
    hc_sensor_quality_t quality;
    hc_protection_condition_t condition;
    bool warning, pending, confirmed, qualified;
    uint32_t confirming_samples;
    uint64_t confirmation_us, last_sequence;
    int64_t last_sample_us, last_completion_us;
} hc_protection_channel_t;

/* Frozen native data at the first protective decision. Output and recovery
 * shutdown result is appended separately by Safety from the Control owner. */
typedef struct {
    bool valid, current_valid, temperature_valid;
    int64_t accepted_us, current_sample_us, temperature_sample_us;
    int64_t current_ua;
    int16_t temperature_q4;
    hc_sensor_quality_t current_quality, temperature_quality;
    bool current_extrapolated, current_context_changed;
} hc_safety_trip_t;

typedef struct {
    int64_t timestamp_us;
    uint32_t revision;
    bool emergency_latched;
    hc_emergency_reason_t reason;
    hc_subsystem_status_t safety_status;
    bool acquisition_request_valid;
    bool current_accelerated, temperature_accelerated;
    hc_protection_channel_t current, temperature;
    hc_safety_trip_t trip;
    hc_shutdown_record_t shutdown;
    uint32_t emergency_generation, cause_flags;
    uint32_t cause_occurrences[HC_EMERGENCY_REASON_COUNT];
    uint32_t input_read_errors, publication_errors;
    uint64_t service_interval_us, max_service_interval_us;
    uint32_t progress_faults, optional_progress_faults;
    uint32_t recovery_blockers;
    uint32_t recovery_requests, recovery_denied, recovery_provisional, recovery_cancelled;
    uint32_t recovery_committed, recovery_consumed;
    bool recovery_eligible;
} hc_safety_snapshot_t;

typedef enum { HC_FRAME_USER = 0, HC_FRAME_SYSTEM, HC_FRAME_BLACK } hc_frame_kind_t;
typedef enum { HC_FRAME_COMPLETED = 0, HC_FRAME_INTERRUPTED, HC_FRAME_FAILED } hc_frame_result_t;
typedef struct {
    uint64_t request_revision, settings_revision, power_revision;
    uint32_t emergency_generation;
    hc_frame_kind_t kind;
    bool mandatory;
    uint16_t animation_id;
    int32_t parameter;
    uint8_t brightness;
} hc_frame_metadata_t;
typedef struct {
    bool valid;
    uint64_t frame_id;
    int64_t timestamp_us;
    hc_frame_metadata_t metadata;
    hc_frame_result_t result;
} hc_render_completion_t;
typedef struct {
    uint64_t count, sum_us, min_us, max_us;
} hc_render_timing_t;
typedef struct {
    bool valid, tx_permission, scheduling_active;
    int64_t timestamp_us;
    hc_subsystem_status_t transport_status;
    uint32_t requested_hz, driver_khz, max_transfer_bytes, frame_bytes, reset_us;
    uint32_t framebuffer_bytes, lut_bytes, dma_storage_bytes;
    uint8_t buffer_count, free_count, ready_count, outstanding_count, quarantine_count, max_outstanding;
    uint32_t period_us;
    bool requested_valid, prepared_valid, submitted_valid, completed_valid;
    uint64_t requested_revision, prepared_revision, submitted_revision, completed_revision;
    uint64_t prepared, submitted, completed, returned, missed, dropped;
    uint64_t encode_errors, tx_errors, timeouts;
    hc_render_timing_t render_time, encode_time, tx_time, frame_interval, jitter;
    uint32_t fault_count, first_fault, last_fault;
    int32_t first_error, last_error;
    int64_t first_fault_us, last_fault_us;
    hc_render_completion_t latest_completion, mandatory_completion;
    /* Independent of the latest SYSTEM/BLACK completion. Historical only
     * outside ACTIVE; Control validates generation and settings metadata. */
    hc_render_completion_t confirmed_user;
    uint64_t drained_request_revision;
    /* Render-owned operational metrics, independent of UART. Full frame bytes
     * exclude role metadata. Simulation counters are cumulative since boot. */
    uint32_t frozen_frame_bytes;
    bool fire_stats_valid;
    uint64_t fire_steps, fire_dropped_steps, fire_catchup_hits;
} hc_render_snapshot_t;

enum { HC_COMM_PEER_METRIC_MAX = 6 };
typedef struct {
    uint64_t device_id, last_exchange_us;
    uint8_t availability; /* ENP 0 UNKNOWN / 1 ONLINE / 2 STALE / 3 OFFLINE. */
    bool session_current, rssi_valid;
    int8_t rssi_dbm;
    uint64_t rssi_us;
    uint64_t rtt_count, rtt_sum_us, rtt_min_us, rtt_max_us, rtt_last_us;
} hc_communication_peer_metrics_t;

/* Communication owner publishes a value copy; no SDK types, keys, or handles
 * in the shared diagnostics ABI. Radio metadata is not authenticated liveness.
 * No-attempt, configuration, timestamp and heap validity are independent. */
typedef struct {
    bool valid, transport_valid, radio_config_valid, init_heap_valid;
    bool rx_time_valid, tx_time_valid, tx_latency_valid, tx_locked, tx_in_flight;
    bool cleanup_complete, power_save_disabled;
    hc_subsystem_status_t status;
    int64_t timestamp_us;
    uint8_t radio_state, failed_stage, channel, bandwidth_mhz, encrypted_peers;
    uint8_t rx_capacity, rx_occupancy, rx_high_water;
    uint8_t tx_capacity, tx_occupancy, tx_high_water;
    int32_t last_error, cleanup_error;
    uint32_t version;
    uint64_t max_service_us, rx_callbacks, rx_enqueued, rx_invalid, rx_rejected, rx_drops;
    uint64_t rx_unhandled, tx_submitted, tx_mac_success, tx_mac_fail, tx_sdk_errors;
    uint64_t tx_timeouts, tx_unexpected_callbacks, tx_late_callbacks;
    uint64_t tx_queue_drops, tx_submission_rejected, tx_discarded, tx_completions;
    uint64_t last_rx_us, last_tx_us, last_tx_latency_us, max_tx_latency_us;
    uint32_t internal_before, internal_after_init, dma_before, dma_after_init;
    bool session_diagnostics_valid;
    uint64_t enp_invalid, enp_unauthorized, enp_auth_failed, enp_replay;
    bool receipt_diagnostics_valid;
    uint8_t receipt_used;
    uint64_t duplicate_requests, receipt_retransmissions;
    uint8_t peer_count;
    hc_communication_peer_metrics_t peers[HC_COMM_PEER_METRIC_MAX];
} hc_communication_metrics_t;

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
    hc_task_progress_t progress;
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
    bool input_metrics_valid, input_progress_failed;
    hc_input_metrics_t input_metrics;
    bool commands_valid;
    uint32_t queue_occupancy, queue_high_water;
    uint32_t commands_accepted, commands_busy, commands_rejected;
    uint32_t completed_unsupported, completed_safety_blocked;
    uint32_t command_results[HC_COMMAND_RESULT_COUNT];
    uint32_t admission_not_ready, admission_invalid, admission_safety_blocked;
    bool command_last_valid;
    hc_command_source_t command_last_source;
    hc_command_operation_t command_last_operation;
    hc_command_result_t command_last_result;
    uint32_t command_last_identifier;
    hc_control_state_t control;
    bool control_valid, render_valid, telemetry_valid, safety_valid, emergency_valid;
    bool standby, render_tx_permission, emergency_latched;
    bool current_valid, temperature_valid;
    uint64_t current_age_us, temperature_age_us;
    bool current_fresh, temperature_fresh;
    bool telemetry_safety_request_valid;
    uint32_t telemetry_publication_errors, telemetry_input_read_errors;
    hc_current_channel_t current;
    hc_temperature_channel_t temperature;
    hc_energy_snapshot_t energy;
    uint64_t energy_elapsed_us;
    bool energy_time_valid;
    hc_emergency_reason_t emergency_reason;
    uint32_t emergency_generation, emergency_cause_flags;
    hc_safety_snapshot_t safety;
    hc_subsystem_status_t control_status, power_status, renderer_status, transport_status;
    hc_subsystem_status_t telemetry_status, safety_status, communication_status;
    /* Render diagnostics copied independently of the Control mailbox. */
    bool render_metrics_valid, communication_metrics_valid;
    bool communication_progress_valid, communication_progress_failed, communication_metrics_stale;
    uint64_t communication_age_us;
    hc_communication_metrics_t communication_metrics;
    bool render_fps_valid;
    uint32_t render_fps_milli;
    uint64_t render_age_us;
    hc_render_snapshot_t render_metrics;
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
