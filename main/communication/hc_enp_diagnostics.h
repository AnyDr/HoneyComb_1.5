#ifndef HC_ENP_DIAGNOSTICS_H
#define HC_ENP_DIAGNOSTICS_H

#include "hc_enp_metrics.h"

/* Communication owner only. Existing owner copies, bounded pages, no sensor
 * acquisition or diagnostic logging. All 11 groups; unsupported/unavailable
 * individual live sources return N/A without removing the registered ID. */
enp_response_status_t hc_enp_diagnostics_read(uint8_t group,uint16_t cursor,
    uint64_t now_us,uint8_t *out,size_t capacity,size_t *written);

#endif
