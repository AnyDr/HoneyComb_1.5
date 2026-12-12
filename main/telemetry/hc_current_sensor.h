#ifndef HC_CURRENT_SENSOR_H
#define HC_CURRENT_SENSOR_H

#include "hc_types.h"

/* Only HC_Telemetry calls these functions. Init in PREPARE allocates ADC
 * resources without sampling; service after RELEASE attempts at most one
 * conversion. Caller owns the current channel in its Telemetry Snapshot.
 * Failures are retained and retried; no power or Safety decisions here. */
void hc_current_sensor_init(hc_current_channel_t *channel);
bool hc_current_sensor_service(hc_current_channel_t *channel);
/* Called before each service opportunity; NULL means context not observed.
 * Refresh revision is monotonic, zero means no request. */
bool hc_current_sensor_observe(hc_current_channel_t *channel,
                               const hc_measurement_context_t *context,
                               uint64_t refresh_revision);
/* After observing a fresh post-batch context, before publishing the new attempt. */
void hc_current_sensor_close_context(hc_current_channel_t *channel);

#endif
