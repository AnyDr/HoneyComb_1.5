#ifndef HC_DIAGNOSTIC_CONFIG_H
#define HC_DIAGNOSTIC_CONFIG_H

/* All implemented optional diagnostic switches live here. Edit 0/1, rebuild.
 * UART views select output only, not owner data, Safety or TX permission.
 * Operational build: disable optional Monitor/logging/profiling as needed. */
#ifndef HC_SYS_MONITOR_ENABLED
#define HC_SYS_MONITOR_ENABLED 1
#endif
#ifndef HC_SYS_MONITOR_LOG_ENABLED
#define HC_SYS_MONITOR_LOG_ENABLED 1
#endif
#ifndef HC_SYS_MONITOR_INIT_MEMORY
#define HC_SYS_MONITOR_INIT_MEMORY 0
#endif
#ifndef HC_SYS_MONITOR_TASK_DETAILS
#define HC_SYS_MONITOR_TASK_DETAILS 0
#endif
#ifndef HC_SYS_MONITOR_PROFILING
#define HC_SYS_MONITOR_PROFILING 0
#endif

/* M06.C qualification: System, Render & Transport, Telemetry only; Encoder Commands independent. */
#ifndef HC_DIAG_SYSTEM_ENABLED
#define HC_DIAG_SYSTEM_ENABLED 1
#endif
#ifndef HC_DIAG_CONTROL_ENABLED
#define HC_DIAG_CONTROL_ENABLED 0
#endif
#ifndef HC_DIAG_COMMANDS_ENABLED
#define HC_DIAG_COMMANDS_ENABLED 0
#endif
#ifndef HC_DIAG_POWER_ENABLED
#define HC_DIAG_POWER_ENABLED 0
#endif
#ifndef HC_DIAG_PRESENTATION_ENABLED
#define HC_DIAG_PRESENTATION_ENABLED 0
#endif
#ifndef HC_DIAG_RENDER_TRANSPORT_ENABLED
#define HC_DIAG_RENDER_TRANSPORT_ENABLED 1
#endif
#ifndef HC_DIAG_TELEMETRY_ENABLED
#define HC_DIAG_TELEMETRY_ENABLED 1
#endif
#ifndef HC_DIAG_SAFETY_ENABLED
#define HC_DIAG_SAFETY_ENABLED 0
#endif
#ifndef HC_DIAG_INPUT_AUDIO_ENABLED
#define HC_DIAG_INPUT_AUDIO_ENABLED 0
#endif
#ifndef HC_DIAG_COMMUNICATION_ENABLED
#define HC_DIAG_COMMUNICATION_ENABLED 0
#endif
#ifndef HC_DIAG_IPC_ENABLED
#define HC_DIAG_IPC_ENABLED 0
#endif

/* Diagnostic isolation only; unavailable channel is not a safety bypass. */
#ifndef HC_CURRENT_ENABLED
#define HC_CURRENT_ENABLED 1
#endif
#ifndef HC_TEMPERATURE_ENABLED
#define HC_TEMPERATURE_ENABLED 1
#endif

/* Encoder commands: semantic input, command/results, power, presentation
 * and result audio events; independent of periodic UART report selection.
 * Uses existing Monitor for output; no event storage when Monitor is off. */
#ifndef HC_DIAG_ENCODER_COMMANDS_ENABLED
#define HC_DIAG_ENCODER_COMMANDS_ENABLED 1
#endif

/* Encoder raw AB logging is independent of functional detent decoding. */
#ifndef HC_ENCODER_RAW_AB_LOG
#define HC_ENCODER_RAW_AB_LOG 0
#endif

/* Render & Transport: active RAM-only benchmark, once after RELEASE.
 * Enable only for an isolated, separately authorized hardware test.
 * No TX grant, no LED power activation; disabled test code is excluded. */
#ifndef HC_DIAG_TEST_HEADLESS_RENDER
#define HC_DIAG_TEST_HEADLESS_RENDER 0
#endif

/* Isolated one-shot SPI test. Never energizes Gate or /OE. */
#ifndef HC_DIAG_TEST_BLACK_FRAME_TX
#define HC_DIAG_TEST_BLACK_FRAME_TX 0
#endif
#if HC_DIAG_TEST_BLACK_FRAME_TX
/* Total software admission/completion window, distinct from DMA timeout. */
#define HC_DIAG_BLACK_FRAME_WINDOW_US INT64_C(250000)
#endif
/* Finite static-revision test, isolated LED power/DATA only. */
#ifndef HC_DIAG_TEST_STATIC_DIRTY
#define HC_DIAG_TEST_STATIC_DIRTY 0
#endif
#if HC_DIAG_TEST_STATIC_DIRTY
#define HC_DIAG_STATIC_WINDOW_US INT64_C(4000000)
#define HC_DIAG_STATIC_STEP_US INT64_C(500000)
#define HC_DIAG_STATIC_FRAMES 3U
#endif
/* Isolated sustained dynamic TX; one finite grant per boot. */
#ifndef HC_DIAG_TEST_DYNAMIC_30FPS
#define HC_DIAG_TEST_DYNAMIC_30FPS 0
#endif
#if HC_DIAG_TEST_DYNAMIC_30FPS
#define HC_DIAG_DYNAMIC_WINDOW_US INT64_C(60000000)
#endif
#define HC_DIAG_ACTIVE_PROFILE (HC_DIAG_TEST_HEADLESS_RENDER || HC_DIAG_TEST_BLACK_FRAME_TX || \
                                HC_DIAG_TEST_STATIC_DIRTY || HC_DIAG_TEST_DYNAMIC_30FPS)

_Static_assert(HC_DIAG_TEST_HEADLESS_RENDER + HC_DIAG_TEST_BLACK_FRAME_TX + HC_DIAG_TEST_STATIC_DIRTY +
               HC_DIAG_TEST_DYNAMIC_30FPS <= 1,
               "Select only one active Render diagnostic test");

#define HC_CHECK_DIAG_BOOL(value) \
    _Static_assert((value) == 0 || (value) == 1, #value " must be 0 or 1")
HC_CHECK_DIAG_BOOL(HC_SYS_MONITOR_ENABLED);
HC_CHECK_DIAG_BOOL(HC_SYS_MONITOR_LOG_ENABLED);
HC_CHECK_DIAG_BOOL(HC_SYS_MONITOR_INIT_MEMORY);
HC_CHECK_DIAG_BOOL(HC_SYS_MONITOR_TASK_DETAILS);
HC_CHECK_DIAG_BOOL(HC_SYS_MONITOR_PROFILING);
HC_CHECK_DIAG_BOOL(HC_DIAG_SYSTEM_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_CONTROL_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_COMMANDS_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_POWER_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_PRESENTATION_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_RENDER_TRANSPORT_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_TELEMETRY_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_SAFETY_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_INPUT_AUDIO_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_COMMUNICATION_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_IPC_ENABLED);
HC_CHECK_DIAG_BOOL(HC_ENCODER_RAW_AB_LOG);
HC_CHECK_DIAG_BOOL(HC_DIAG_ENCODER_COMMANDS_ENABLED);
HC_CHECK_DIAG_BOOL(HC_CURRENT_ENABLED);
HC_CHECK_DIAG_BOOL(HC_TEMPERATURE_ENABLED);
HC_CHECK_DIAG_BOOL(HC_DIAG_TEST_HEADLESS_RENDER);
HC_CHECK_DIAG_BOOL(HC_DIAG_TEST_BLACK_FRAME_TX);
HC_CHECK_DIAG_BOOL(HC_DIAG_TEST_STATIC_DIRTY);
HC_CHECK_DIAG_BOOL(HC_DIAG_TEST_DYNAMIC_30FPS);
#undef HC_CHECK_DIAG_BOOL

/* Derived condition, not an operator setting. No empty periodic report. */
#define HC_DIAG_UART_REPORT_ENABLED (HC_SYS_MONITOR_LOG_ENABLED && ( \
    HC_DIAG_SYSTEM_ENABLED || HC_DIAG_CONTROL_ENABLED || HC_DIAG_COMMANDS_ENABLED || \
    HC_DIAG_POWER_ENABLED || HC_DIAG_PRESENTATION_ENABLED || HC_DIAG_RENDER_TRANSPORT_ENABLED || \
    HC_DIAG_TELEMETRY_ENABLED || HC_DIAG_SAFETY_ENABLED || HC_DIAG_INPUT_AUDIO_ENABLED || \
    HC_DIAG_COMMUNICATION_ENABLED || HC_DIAG_IPC_ENABLED))


/* Fire Simulation visualization only. No effect on simulation, power or TX. */
#ifndef HC_FIRE_LAYER_COLOR_ENABLED
#define HC_FIRE_LAYER_COLOR_ENABLED 0
#endif
#ifndef HC_FIRE_SINGLE_LAYER_ENABLED
#define HC_FIRE_SINGLE_LAYER_ENABLED 0
#endif
#ifndef HC_FIRE_SINGLE_LAYER
#define HC_FIRE_SINGLE_LAYER 0 /* 0=field,1=tongues,2=jets,3=islands,4=crown,5=petals,6=sparks */
#endif
#if (HC_FIRE_LAYER_COLOR_ENABLED != 0 && HC_FIRE_LAYER_COLOR_ENABLED != 1) || \
    (HC_FIRE_SINGLE_LAYER_ENABLED != 0 && HC_FIRE_SINGLE_LAYER_ENABLED != 1)
#error "Fire visualization enables must be 0 or 1"
#endif
#if HC_FIRE_LAYER_COLOR_ENABLED && HC_FIRE_SINGLE_LAYER_ENABLED
#error "Select only one Fire visualization mode"
#endif
#if HC_FIRE_SINGLE_LAYER < 0 || HC_FIRE_SINGLE_LAYER > 6
#error "HC_FIRE_SINGLE_LAYER must be 0..6"
#endif

#endif
