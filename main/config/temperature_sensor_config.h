#ifndef HC_TEMPERATURE_SENSOR_CONFIG_H
#define HC_TEMPERATURE_SENSOR_CONFIG_H

#include <stdint.h>
#include "diagnostic_config.h"

/* V1.0 UART OneWire timing and chapter 04 acquisition contract. */
#define HC_TEMPERATURE_TRANSFER_US       INT64_C(30000)
#define HC_TEMPERATURE_CONVERSION_US     INT64_C(750000)
#define HC_TEMPERATURE_SLOTS             16U
#define HC_TEMPERATURE_NORMAL_INTERVAL_US INT64_C(5000000)
#define HC_TEMPERATURE_RETRY_INTERVAL_US INT64_C(5000000)
#define HC_TEMPERATURE_CACHE_MAX_AGE_US  INT64_C(10000000)
#define HC_TEMPERATURE_SAFETY_OVERDUE_US INT64_C(10000000)

_Static_assert(HC_TEMPERATURE_SLOTS == 16U, "Approved UART transfer capacity");
_Static_assert(HC_TEMPERATURE_CONVERSION_US >= INT64_C(750000),
               "12-bit conversion wait too short");

#endif
