#ifndef HC_ENP_READ_H
#define HC_ENP_READ_H

#include "hc_enp_session.h"

/* Communication owner only. Ingress must come directly from the authenticated
 * session gate. Read-only services never change subscriptions, application
 * settings, command admission or Safety. Unsupported services remain unhandled
 * until implemented. The caller queues a successfully encoded reply. */
hc_enp_rx_result_t hc_enp_read_request(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_catalogue_t *catalogue,
    const hc_enp_ingress_t *ingress, uint64_t now_us,
    uint8_t *packet, size_t capacity, size_t *written);

#endif
