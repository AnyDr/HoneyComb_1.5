#ifndef HC_TEMPERATURE_SENSOR_H
#define HC_TEMPERATURE_SENSOR_H

#include "hc_types.h"

/* HC_Telemetry only. Init in PREPARE; acquisition after RELEASE.
 * One progression per service opportunity; caller owns snapshot data. */
void hc_temperature_sensor_init(hc_temperature_channel_t *channel);
bool hc_temperature_sensor_service(hc_temperature_channel_t *channel);

#endif
