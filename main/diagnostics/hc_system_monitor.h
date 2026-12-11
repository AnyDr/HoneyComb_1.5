#ifndef HC_SYSTEM_MONITOR_H
#define HC_SYSTEM_MONITOR_H

#include "hc_types.h"

/* Bootstrap only, before RELEASE. No-op if monitor/init sampling disabled. */
void hc_system_monitor_init_memory_before(void);
void hc_system_monitor_init_memory_after(hc_system_snapshot_t *system);

/* HC_Monitor only, after RELEASE; sole System Snapshot writer from then on. */
void hc_system_monitor_run(void);

#endif
