#ifndef HC_ENP_STATE_H
#define HC_ENP_STATE_H

#include "enp_protocol.h"

/* Communication owner only. Bounded nonblocking copies, no control action.
 * A coherent authority read does not imply an atomic cross-owner snapshot.
 * On error no response data is valid. */
enp_response_status_t hc_enp_state_read(uint64_t now_us, uint8_t *out, size_t capacity);

#endif
