#ifndef HC_CURRENT_SENSOR_CONFIG_H
#define HC_CURRENT_SENSOR_CONFIG_H

#include <stdint.h>
#include "diagnostic_config.h"

/* V1.0 measured fit, positive primary direction. The offset is a fitted
 * intercept, not a measured zero-current point. Threshold range is unqualified. */
#define HC_CURRENT_ZERO_OFFSET_UV      INT64_C(1675784)
#define HC_CURRENT_SENSITIVITY_UV_PER_A INT64_C(11705)
#define HC_CURRENT_NOMINAL_SUPPLY_MV   INT64_C(12000)
#define HC_CURRENT_VALIDATED_MIN_UA    INT64_C(38000)
#define HC_CURRENT_VALIDATED_MAX_UA    INT64_C(4758000)
#define HC_CURRENT_MIN_MV              150
#define HC_CURRENT_MAX_MV              2450
#define HC_CURRENT_RAW_MAX             4095
#define HC_CURRENT_SAMPLE_COUNT        16U
#define HC_CURRENT_SAMPLE_INTERVAL_US  INT64_C(20000)
#define HC_CURRENT_NORMAL_INTERVAL_US  INT64_C(5000000)
#define HC_CURRENT_FAST_INTERVAL_US INT64_C(1000000)
#define HC_CURRENT_INITIAL_GRACE_US INT64_C(10000000)
#define HC_CURRENT_RETRY_INTERVAL_US   INT64_C(5000000)
#define HC_CURRENT_SETTINGS_DEBOUNCE_US INT64_C(500000)
#define HC_CURRENT_CACHE_MAX_AGE_US    INT64_C(5000000)
#define HC_CURRENT_SAFETY_OVERDUE_US    INT64_C(7000000)

/* Arithmetic bounds for the approved fixed calibration and ADC interval. */
#define HC_CURRENT_DELTA_BOUND_UV (HC_CURRENT_MAX_MV * INT64_C(1000) + HC_CURRENT_ZERO_OFFSET_UV)
_Static_assert(HC_CURRENT_ZERO_OFFSET_UV >= 0 && HC_CURRENT_SENSITIVITY_UV_PER_A > 0 &&
               HC_CURRENT_NOMINAL_SUPPLY_MV > 0, "Invalid current calibration");
_Static_assert(HC_CURRENT_MIN_MV > 0 && HC_CURRENT_MAX_MV >= HC_CURRENT_MIN_MV &&
               HC_CURRENT_SAMPLE_COUNT == 16U &&
               HC_CURRENT_MAX_MV <= UINT32_MAX / HC_CURRENT_SAMPLE_COUNT,
               "Invalid ADC batch configuration");
_Static_assert(HC_CURRENT_DELTA_BOUND_UV <= INT64_MAX / INT64_C(1000000) &&
               (HC_CURRENT_DELTA_BOUND_UV * INT64_C(1000000) /
                HC_CURRENT_SENSITIVITY_UV_PER_A + 1) <=
                INT64_MAX / HC_CURRENT_NOMINAL_SUPPLY_MV, "Current conversion overflow");
_Static_assert(HC_CURRENT_VALIDATED_MIN_UA >= 0 &&
               HC_CURRENT_VALIDATED_MAX_UA >= HC_CURRENT_VALIDATED_MIN_UA,
               "Invalid measured Hall range");

_Static_assert(HC_CURRENT_FAST_INTERVAL_US > 0 &&
               HC_CURRENT_FAST_INTERVAL_US <= HC_CURRENT_NORMAL_INTERVAL_US &&
               HC_CURRENT_RETRY_INTERVAL_US > 0 && HC_CURRENT_CACHE_MAX_AGE_US > 0 &&
               HC_CURRENT_SAFETY_OVERDUE_US > HC_CURRENT_NORMAL_INTERVAL_US &&
               HC_CURRENT_INITIAL_GRACE_US >= HC_CURRENT_NORMAL_INTERVAL_US,
               "Invalid current acquisition timing");

#endif
