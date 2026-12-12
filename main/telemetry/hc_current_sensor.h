#ifndef HC_CURRENT_SENSOR_H
#define HC_CURRENT_SENSOR_H

#include "hc_types.h"

/* Only HC_Telemetry calls these functions. Init in PREPARE allocates ADC
 * resources without sampling; service after RELEASE attempts at most one
 * conversion. Caller owns the current channel in its Telemetry Snapshot.
 * Failures are retained and retried; no power or Safety decisions here. */
void hc_current_sensor_init(hc_current_channel_t *channel);
bool hc_current_sensor_service(hc_current_channel_t *channel);

#endif
