#ifndef HC_ENP_SAFETY_H
#define HC_ENP_SAFETY_H
#include "enp_protocol.h"

/* Communication owner only. Existing authority and retained owner data;
 * never initiates recovery, changes outputs or acknowledges an incident. */
enp_response_status_t hc_enp_safety_read(uint64_t now_us, uint8_t *out, size_t capacity);
enp_response_status_t hc_enp_incident_read(uint64_t now_us, uint8_t *out, size_t capacity);
#endif
