#ifndef HC_ENERGY_METER_H
#define HC_ENERGY_METER_H

#include "hc_types.h"

/* Exclusive HC_Telemetry owner, RAM-only, once per RELEASE. */
void hc_energy_meter_init(hc_energy_snapshot_t *energy, int64_t release_us);
/* Observe every available Control power context, including between batches.
 * NULL means unknown; a gap/change precludes confident attribution. */
void hc_energy_meter_observe(const hc_measurement_context_t *context);
/* Call only on a completed new attempt, after closing the batch context.
 * No sensor read, lock, allocation or Safety decision. */
void hc_energy_meter_accept(hc_energy_snapshot_t *energy,
                            const hc_current_channel_t *channel, int64_t now);

#endif
