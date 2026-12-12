#ifndef HC_DIAGNOSTIC_CONFIG_H
#define HC_DIAGNOSTIC_CONFIG_H

/* Logical UART views, not wire-protocol IDs, acquisition switches or TX
 * permissions. Selecting a view must not change its producer's behavior. */
#define HC_DIAG_GROUP_SYSTEM           (1U << 0)
#define HC_DIAG_GROUP_CONTROL          (1U << 1)
#define HC_DIAG_GROUP_COMMANDS         (1U << 2)
#define HC_DIAG_GROUP_POWER            (1U << 3)
#define HC_DIAG_GROUP_PRESENTATION     (1U << 4)
#define HC_DIAG_GROUP_RENDER_TRANSPORT (1U << 5)
#define HC_DIAG_GROUP_TELEMETRY        (1U << 6)
#define HC_DIAG_GROUP_SAFETY           (1U << 7)
#define HC_DIAG_GROUP_INPUT_AUDIO      (1U << 8)
#define HC_DIAG_GROUP_COMMUNICATION    (1U << 9)
#define HC_DIAG_GROUP_IPC              (1U << 10)
#define HC_DIAG_GROUP_ALL              ((1U << 11) - 1U)

/* Development default: all views. Zero suppresses periodic view formatting
 * only; boot messages, warnings/errors and collection remain independent. */
#ifndef HC_DIAG_UART_GROUP_MASK
#define HC_DIAG_UART_GROUP_MASK HC_DIAG_GROUP_ALL
#endif
#define HC_DIAG_UART_GROUP_ENABLED(group) (((HC_DIAG_UART_GROUP_MASK) & (group)) != 0U)
_Static_assert(((HC_DIAG_UART_GROUP_MASK) & HC_DIAG_GROUP_ALL) == (HC_DIAG_UART_GROUP_MASK),
               "Unknown diagnostic UART group bit");

/* Existing optional details/profiling, with unchanged defaults. No active
 * diagnostic program or grant is enabled by any of these settings. */
#ifndef HC_SYS_MONITOR_TASK_DETAILS
#define HC_SYS_MONITOR_TASK_DETAILS 0
#endif
#ifndef HC_SYS_MONITOR_PROFILING
#define HC_SYS_MONITOR_PROFILING 0
#endif

#endif
