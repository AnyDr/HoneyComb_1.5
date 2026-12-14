#ifndef HC_ENP_SESSION_H
#define HC_ENP_SESSION_H

#include "hc_provisioning.h"
#include "enp_auth.h"

/* M08.B.5.2: authenticated responder INIT/CHALLENGE only. No installed
 * session, ONLINE status, application dispatch or command authorization. */
enum { HC_HELLO_BODY_SIZE = 37, HC_HELLO_MAX_REPLIES = 3 };
#define HC_HELLO_STAGE_US UINT64_C(250000)
#define HC_HELLO_PENDING_US UINT64_C(2000000)

typedef struct {
    uint64_t source_boot, deadline_us;
    uint8_t initiator[ENP_TOKEN_SIZE], responder[ENP_TOKEN_SIZE];
    uint16_t tx_ceiling, rx_ceiling;
    uint8_t replies;
} hc_hello_pending_t;

typedef struct {
    enp_auth_t auth;
    uint64_t boot_id;
    hc_hello_pending_t pending[HC_PROVISION_MAX_PEERS];
} hc_enp_session_t;

typedef enum {
    HC_ENP_INIT_IGNORED = 0, HC_ENP_INIT_REPLY, HC_ENP_INIT_ERROR
} hc_enp_init_result_t;

/* Call only after radio is READY: active Wi-Fi supplies RNG entropy.
 * Bounded attempts; never use a timestamp, counter or synthetic fallback. */
bool hc_enp_random_nonzero(void *data, size_t length);
bool hc_enp_session_init(hc_enp_session_t *session);
void hc_enp_session_deinit(hc_enp_session_t *session);

/* One pending handshake per provisioned logical peer, same challenge on
 * duplicate INIT, at most three generated replies per pending lifetime.
 * The caller queues the reply to rx->source. No session is installed. */
hc_enp_init_result_t hc_enp_session_challenge(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_espnow_rx_t *rx, uint64_t now_us,
    uint8_t *packet, size_t capacity, size_t *written);

#endif
