#ifndef HC_ENP_SESSION_H
#define HC_ENP_SESSION_H

#include "hc_provisioning.h"
#include "hc_enp_catalogue.h"
#include "enp_auth.h"

enum { HC_HELLO_BODY_SIZE = 37, HC_HELLO_MAX_REPLIES = 3 };
#define HC_HELLO_STAGE_US UINT64_C(250000)
#define HC_HELLO_PENDING_US UINT64_C(2000000)
#define HC_SESSION_RETENTION_US UINT64_C(1800000000)

typedef struct {
    uint64_t source_boot, deadline_us;
    uint8_t initiator[ENP_TOKEN_SIZE], responder[ENP_TOKEN_SIZE];
    uint16_t tx_ceiling, rx_ceiling;
    uint8_t replies;
} hc_hello_pending_t;

/* Responder-side installed session. Retain source_boot and command watermark
 * even after token expiry, until a fresh handshake proves a new peer boot.
 * The future command receipt service owns the watermark, not HELLO retries. */
typedef struct {
    bool established;
    uint64_t source_boot, last_exchange_us;
    uint8_t initiator[ENP_TOKEN_SIZE], responder[ENP_TOKEN_SIZE];
    uint16_t tx_ceiling, rx_ceiling;
    uint32_t rx_sequence, tx_sequence, command_watermark;
} hc_enp_peer_session_t;

typedef struct {
    enp_auth_t auth;
    uint64_t boot_id;
    hc_hello_pending_t pending[HC_PROVISION_MAX_PEERS];
    hc_enp_peer_session_t peers[HC_PROVISION_MAX_PEERS];
} hc_enp_session_t;

typedef enum {
    HC_ENP_RX_IGNORED = 0, HC_ENP_RX_REPLY, HC_ENP_RX_ORDINARY, HC_ENP_RX_ERROR
} hc_enp_rx_result_t;

typedef struct {
    unsigned peer_index;
    enp_packet_view_t view; /* Borrows rx packet; only valid on RX_ORDINARY. */
} hc_enp_ingress_t;

/* Call only after radio is READY: active Wi-Fi supplies RNG entropy.
 * Bounded attempts; never use a timestamp, counter or synthetic fallback. */
bool hc_enp_random_nonzero(void *data, size_t length);
bool hc_enp_session_init(hc_enp_session_t *session);
void hc_enp_session_deinit(hc_enp_session_t *session);
bool hc_enp_session_current(const hc_enp_peer_session_t *peer, uint64_t now_us);

/* Authenticate and bind transport/identity before any mutation. Responder
 * INIT/CONFIRM builds CHALLENGE/READY from real cached catalogue summary.
 * Ordinary frames consume their sequence only after all session checks;
 * caller still validates service semantics and permissions before dispatch.
 * Only actual valid application exchanges may refresh last_exchange_us.
 * No command admission or heartbeat scheduling in this module yet. */
hc_enp_rx_result_t hc_enp_session_receive(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_catalogue_t *catalogue,
    const hc_espnow_rx_t *rx, uint64_t now_us,
    uint8_t *packet, size_t capacity, size_t *written, hc_enp_ingress_t *ingress);

#endif
