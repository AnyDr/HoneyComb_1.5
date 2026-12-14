#ifndef HC_ENP_COMMAND_H
#define HC_ENP_COMMAND_H
#include "hc_enp_session.h"
#include "hc_enp_receipts.h"

/* Communication owner only, after authenticated session_receive. All new
 * admitted commands use the existing Control FIFO; no execution ACK. */
hc_enp_rx_result_t hc_enp_command_request(hc_enp_receipts_t *ledger,
    hc_enp_session_t *session,const hc_provisioning_t *config,
    const hc_enp_ingress_t *ingress,uint64_t now_us,
    uint8_t *packet,size_t capacity,size_t *written);

#endif
