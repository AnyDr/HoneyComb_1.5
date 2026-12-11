#ifndef HC_SYSTEM_MONITOR_CONFIG_H
#define HC_SYSTEM_MONITOR_CONFIG_H

/* APPROVED development controls. Operational builds use LOG_ENABLED=0.
 * That disables periodic formatting/logs, not collection or publication.
 * Boot/errors and stack threshold transitions are independent.
 */
#define HC_SYS_MONITOR_ENABLED          1
#define HC_SYS_MONITOR_LOG_ENABLED      1
#define HC_SYS_MONITOR_PERIOD_MS        5000U
#define HC_SYS_MONITOR_TASK_DETAILS     0
#define HC_SYS_MONITOR_PROFILING        0
#define HC_SYS_MONITOR_INIT_MEMORY      1
#define HC_SYS_MONITOR_STACK_WARN_PERCENT 25U
#define HC_SYS_MONITOR_STACK_CRITICAL_BYTES 512U

#define HC_CHECK_MONITOR_BOOL(value) \
    _Static_assert((value) == 0 || (value) == 1, #value " must be 0 or 1")
HC_CHECK_MONITOR_BOOL(HC_SYS_MONITOR_ENABLED);
HC_CHECK_MONITOR_BOOL(HC_SYS_MONITOR_LOG_ENABLED);
HC_CHECK_MONITOR_BOOL(HC_SYS_MONITOR_TASK_DETAILS);
HC_CHECK_MONITOR_BOOL(HC_SYS_MONITOR_PROFILING);
HC_CHECK_MONITOR_BOOL(HC_SYS_MONITOR_INIT_MEMORY);
#undef HC_CHECK_MONITOR_BOOL
_Static_assert(HC_SYS_MONITOR_PERIOD_MS > 0U, "Monitor period must be positive");
_Static_assert(HC_SYS_MONITOR_STACK_WARN_PERCENT > 0U &&
               HC_SYS_MONITOR_STACK_WARN_PERCENT < 100U, "Stack warning percentage invalid");
_Static_assert(HC_SYS_MONITOR_STACK_CRITICAL_BYTES > 0U, "Stack critical threshold invalid");

#endif
