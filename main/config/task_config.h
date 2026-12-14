#ifndef HC_TASK_CONFIG_H
#define HC_TASK_CONFIG_H

#include "freertos/FreeRTOS.h"

/* APPROVED initial task layout; stack sizes are ESP-IDF bytes, not words.
 * These are configuration/budgets only. M02.A/B creates no application tasks.
 * Stack/priority adequacy and watchdog progress timing remain unqualified.
 */
#define HC_SAFETY_TASK_NAME        "HC_Safety"
#define HC_SAFETY_TASK_CORE        0U
#define HC_SAFETY_TASK_PRIORITY    14U
#define HC_SAFETY_TASK_STACK_BYTES 3072U

#define HC_CONTROL_TASK_NAME        "HC_Control"
#define HC_CONTROL_TASK_CORE        0U
#define HC_CONTROL_TASK_PRIORITY    12U
#define HC_CONTROL_TASK_STACK_BYTES 4096U

#define HC_TELEMETRY_TASK_NAME        "HC_Telemetry"
#define HC_TELEMETRY_TASK_CORE        0U
#define HC_TELEMETRY_TASK_PRIORITY    10U
#define HC_TELEMETRY_TASK_STACK_BYTES 4096U

#define HC_INPUT_TASK_NAME        "HC_Input"
#define HC_INPUT_TASK_CORE        0U
#define HC_INPUT_TASK_PRIORITY    8U
#define HC_INPUT_TASK_STACK_BYTES 3072U

#define HC_MONITOR_TASK_NAME        "HC_Monitor"
#define HC_MONITOR_TASK_CORE        0U
#define HC_MONITOR_TASK_PRIORITY    1U
#define HC_MONITOR_TASK_STACK_BYTES 4096U

#define HC_RENDER_TASK_NAME        "HC_Render"
#define HC_RENDER_TASK_CORE        1U
#define HC_RENDER_TASK_PRIORITY    10U
#define HC_RENDER_TASK_STACK_BYTES 6144U

#define HC_COMMUNICATION_TASK_NAME        "HC_Communication"
#define HC_COMMUNICATION_TASK_CORE        0U
#define HC_COMMUNICATION_TASK_PRIORITY    6U
#define HC_COMMUNICATION_TASK_STACK_BYTES 4096U

#define HC_APP_TASK_STACK_BUDGET_BYTES ( \
    HC_SAFETY_TASK_STACK_BYTES + HC_CONTROL_TASK_STACK_BYTES + \
    HC_TELEMETRY_TASK_STACK_BYTES + HC_INPUT_TASK_STACK_BYTES + \
    HC_MONITOR_TASK_STACK_BYTES + HC_RENDER_TASK_STACK_BYTES + \
    HC_COMMUNICATION_TASK_STACK_BYTES)

#define HC_INPUT_SERVICE_INTERVAL_MS     10U
#define HC_TELEMETRY_SERVICE_INTERVAL_MS 10U
#define HC_RENDER_TARGET_FPS             30U
#define HC_SAFETY_PROGRESS_TIMEOUT_US    100000U
#define HC_CONTROL_PROGRESS_TIMEOUT_US   250000U
#define HC_TELEMETRY_PROGRESS_TIMEOUT_US 250000U
#define HC_RENDER_PROGRESS_TIMEOUT_US    250000U
#define HC_INPUT_PROGRESS_TIMEOUT_US     250000U
#define HC_MONITOR_PROGRESS_TIMEOUT_US   15000000U
#define HC_COMM_PROGRESS_TIMEOUT_US      1000000U /* M08 */
/* Monitor period has one definition in system_monitor_config.h.
 * Sensor measurement intervals differ from Telemetry's service interval.
 * Future render scheduling uses high-resolution deadlines, not tick rounding.
 */

_Static_assert(CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ == 160, "CPU must remain 160 MHz");
_Static_assert(configNUMBER_OF_CORES == 2, "Two-core ESP-IDF SMP is required");
_Static_assert(configTICK_RATE_HZ == 100, "Approved tick rate is 100 Hz");
#ifdef CONFIG_FREERTOS_SMP
#error "Use the standard ESP-IDF SMP kernel, not the experimental Amazon kernel"
#endif

#define HC_CHECK_TASK(prefix) \
    _Static_assert(prefix##_CORE < configNUMBER_OF_CORES, #prefix " core invalid"); \
    _Static_assert(prefix##_PRIORITY > 0U && prefix##_PRIORITY < configMAX_PRIORITIES, \
                   #prefix " priority invalid"); \
    _Static_assert(prefix##_STACK_BYTES > 0U && \
                   prefix##_STACK_BYTES % sizeof(StackType_t) == 0U, \
                   #prefix " stack size invalid")
HC_CHECK_TASK(HC_SAFETY_TASK);
HC_CHECK_TASK(HC_CONTROL_TASK);
HC_CHECK_TASK(HC_TELEMETRY_TASK);
HC_CHECK_TASK(HC_INPUT_TASK);
HC_CHECK_TASK(HC_MONITOR_TASK);
HC_CHECK_TASK(HC_RENDER_TASK);
HC_CHECK_TASK(HC_COMMUNICATION_TASK);
#undef HC_CHECK_TASK

_Static_assert(HC_APP_TASK_STACK_BUDGET_BYTES == 28672U,
               "Approved application task stack budget changed");
_Static_assert(HC_INPUT_SERVICE_INTERVAL_MS == 10U &&
               HC_TELEMETRY_SERVICE_INTERVAL_MS == 10U && HC_RENDER_TARGET_FPS == 30U,
               "Approved initial service targets changed");

#endif
