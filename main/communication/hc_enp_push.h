#ifndef HC_ENP_PUSH_H
#define HC_ENP_PUSH_H

#include "hc_enp_session.h"

typedef enum {
    HC_TX_SAFETY,HC_TX_RECEIPT,HC_TX_PROTOCOL,HC_TX_STATE,
    HC_TX_TELEMETRY,HC_TX_DIAGNOSTICS,HC_TX_CATALOGUE,HC_TX_RAW,
    HC_TX_CLASS_COUNT
} hc_tx_priority_t;

/* Communication owner only. Prepare at most one latest event/page or active
 * heartbeat strictly above the queued reply priority. No periodic TX queue,
 * no new producer task, no delivery assertion. The caller finalizes/submits
 * immediately or discards. State changes are coalesced per subscriber. */
hc_enp_rx_result_t hc_enp_push_prepare(hc_enp_session_t *session,
    const hc_provisioning_t *config,uint64_t now,hc_tx_priority_t limit,
    unsigned *selected,uint8_t *packet,size_t capacity,size_t *written);

#endif
