#ifndef HC_ENERGY_CONFIG_H
#define HC_ENERGY_CONFIG_H

#include <stdint.h>
#include "current_sensor_config.h"

#define HC_ENERGY_DENOMINATOR UINT64_C(7200000000) /* trapezoid uW*us -> uWh */
#define HC_ENERGY_MAX_GAP_US HC_CURRENT_SAFETY_OVERDUE_US
#define HC_PSU_COEFFICIENT_SCALE UINT64_C(1000000) /* k in ppm */
#ifndef HC_PSU_MODEL_QUALIFIED
#define HC_PSU_MODEL_QUALIFIED 0
#endif
_Static_assert(HC_PSU_MODEL_QUALIFIED == 0 || HC_PSU_MODEL_QUALIFIED == 1,
               "Invalid PSU model qualification flag");
#if HC_PSU_MODEL_QUALIFIED
/* A qualified build must explicitly supply all measured coefficients/bounds. */
#if !defined(HC_PSU_P0_UW) || !defined(HC_PSU_K_PPM) || !defined(HC_PSU_MIN_DC_UW) || !defined(HC_PSU_MAX_DC_UW)
#error "Qualified PSU model needs calibrated P0, k and DC range"
#endif
_Static_assert(HC_PSU_P0_UW >= 0 && HC_PSU_K_PPM >= 0 && HC_PSU_MIN_DC_UW >= 0 &&
               HC_PSU_MAX_DC_UW >= HC_PSU_MIN_DC_UW, "Invalid PSU model coefficients/range");
#endif
#endif
