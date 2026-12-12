#ifndef HC_SYSTEM_MONITOR_CONFIG_H
#define HC_SYSTEM_MONITOR_CONFIG_H

#include "diagnostic_config.h"

/* APPROVED development controls. Operational builds use LOG_ENABLED=0.
 * That disables periodic formatting/logs, not collection or publication.
 * Boot/errors and stack threshold transitions are independent.
 */
#define HC_SYS_MONITOR_PERIOD_MS        5000U
#define HC_SYS_MONITOR_STACK_WARN_PERCENT 25U
#define HC_SYS_MONITOR_STACK_CRITICAL_BYTES 512U

_Static_assert(HC_SYS_MONITOR_PERIOD_MS > 0U, "Monitor period must be positive");
_Static_assert(HC_SYS_MONITOR_STACK_WARN_PERCENT > 0U &&
               HC_SYS_MONITOR_STACK_WARN_PERCENT < 100U, "Stack warning percentage invalid");
_Static_assert(HC_SYS_MONITOR_STACK_CRITICAL_BYTES > 0U, "Stack critical threshold invalid");

#endif
