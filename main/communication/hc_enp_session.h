#ifndef HC_ENP_SESSION_H
#define HC_ENP_SESSION_H

#include "hc_provisioning.h"
#include "hc_enp_catalogue.h"
#include "enp_auth.h"

enum { HC_HELLO_BODY_SIZE = 37, HC_HELLO_MAX_REPLIES = 3 };
#define HC_HELLO_STAGE_US UINT64_C(250000)
#define HC_HELLO_PENDING_US UINT64_C(2000000)
#define HC_SESSION_RETENTION_US UINT64_C(1800000000)
#define HC_HEARTBEAT_INTERVAL_US UINT64_C(2000000)
#define HC_PEER_STALE_US UINT64_C(6000000)
#define HC_PEER_OFFLINE_US UINT64_C(12000000)
#define HC_RECONNECT_INTERVAL_US UINT64_C(5000000)

typedef enum {
    HC_PEER_UNKNOWN = 0, HC_PEER_ONLINE, HC_PEER_STALE, HC_PEER_OFFLINE
} hc_enp_availability_t;

typedef struct {
    uint64_t source_boot, deadline_us;
    uint8_t initiator[ENP_TOKEN_SIZE], responder[ENP_TOKEN_SIZE];
    uint16_t tx_ceiling, rx_ceiling;
    uint8_t replies;
} hc_hello_pending_t;

/* One latest mutation receipt per installed session. A new HELLO install
 * clears this record along with the tokens; boot and logical IDs are implicit
 * in the owning immutable peer slot and session. Zero deadline = retired. */
#define HC_PERMIT_LIFETIME_US UINT64_C(5000000)
typedef struct {
    uint32_t query_id, request_id, generation;
    uint64_t epoch, incident_revision, deadline_us;
    enp_response_status_t status;
    uint8_t token[ENP_TOKEN_SIZE];
} hc_enp_permit_t;

/* One bounded lease and latest mutation receipt per installed session.
 * Retain mutation ID/arguments/result after CLEAR or expiry; a new HELLO
 * resets the whole record, not the command watermark. */
#define HC_SUB_PERIOD_MS 5000u
#define HC_SUB_MAX_LEASE_MS 30000u
#define HC_SUB_MASK 0x3fffu
#define HC_SUB_STATE (1u<<11)
#define HC_SUB_SAFETY (1u<<12)
#define HC_SUB_TELEMETRY (1u<<13)
/* Exact semantic signatures exclude changing sample/frame timestamps.
 * One cursor per stream, no retained serialized pages. */
typedef struct {
    uint64_t next_cycle_us, incident_revision;
    uint16_t telemetry_cursor, diagnostic_cursor, diagnostic_pending;
    uint8_t diagnostic_group, diagnostic_start;
    bool armed, state_seen, safety_seen, telemetry_pending;
    uint8_t state_signature[61], safety_signature[37];
} hc_enp_push_state_t;

typedef struct {
    uint64_t deadline_us;
    uint32_t query_id, request_period_ms, request_lease_ms;
    uint16_t mask, request_mask;
    uint8_t operation;
    enp_response_status_t status;
    hc_enp_push_state_t push;
} hc_enp_subscription_t;

/* Responder-side installed session. Retain source_boot and command watermark
 * even after token expiry, until a fresh handshake proves a new peer boot.
 * The command receipt service advances the watermark, not HELLO retries. */
typedef struct {
    bool established, local_is_initiator, probe_pending;
    uint64_t source_boot, last_exchange_us, last_probe_us;
    uint8_t initiator[ENP_TOKEN_SIZE], responder[ENP_TOKEN_SIZE];
    uint16_t tx_ceiling, rx_ceiling;
    uint32_t rx_sequence, tx_sequence, command_watermark, probe_query;
    hc_enp_permit_t permit;
    hc_enp_subscription_t subscription;
    uint64_t rtt_count, rtt_sum_us, rtt_min_us, rtt_max_us, rtt_last_us;
} hc_enp_peer_session_t;

typedef struct {
    bool valid;
    int8_t dbm;
    uint64_t received_us;
} hc_enp_peer_signal_t;

typedef struct {
    uint64_t invalid, unauthorized, auth_failed, replay;
    hc_enp_peer_signal_t signals[HC_PROVISION_MAX_PEERS];
} hc_enp_session_metrics_t;

typedef struct {
    enp_auth_t auth;
    bool defer_tx; /* Communication owner only; never transmit an unsigned draft. */
    uint64_t boot_id;
    hc_hello_pending_t pending[HC_PROVISION_MAX_PEERS];
    hc_enp_peer_session_t peers[HC_PROVISION_MAX_PEERS];
    hc_enp_session_metrics_t metrics;
} hc_enp_session_t;

typedef enum {
    HC_ENP_RX_IGNORED = 0, HC_ENP_RX_REPLY, HC_ENP_RX_ORDINARY, HC_ENP_RX_ERROR,
    HC_ENP_RX_HANDLED
} hc_enp_rx_result_t;

typedef struct {
    unsigned peer_index;
    uint64_t received_us;
    enp_packet_view_t view; /* Borrows rx packet; only valid on RX_ORDINARY. */
} hc_enp_ingress_t;

/* Call only after radio is READY: active Wi-Fi supplies RNG entropy.
 * Bounded attempts; never use a timestamp, counter or synthetic fallback. */
bool hc_enp_random_nonzero(void *data, size_t length);
bool hc_enp_session_init(hc_enp_session_t *session);
void hc_enp_session_deinit(hc_enp_session_t *session);
bool hc_enp_session_current(const hc_enp_peer_session_t *peer, uint64_t now_us);
hc_enp_availability_t hc_enp_session_availability(const hc_enp_peer_session_t *peer, uint64_t now_us);
/* Owner calls only after an authenticated, valid application exchange. */
void hc_enp_session_note_exchange(hc_enp_peer_session_t *peer, uint64_t received_us);
/* Encode an ordinary packet in the current session; body starts with a
 * reserved 16-byte token field, filled here. Sequence is consumed on encode,
 * never reused after submission rejection. Retires before u32 wrap.
 * In defer_tx mode return a local unsigned draft (sequence placeholder 1),
 * finalized only after priority selection. Other callers encode immediately. */
hc_enp_rx_result_t hc_enp_session_encode(hc_enp_session_t *session,
    const hc_provisioning_t *config, unsigned index, uint64_t now_us, uint8_t type,
    uint8_t *body, size_t body_length, uint8_t *packet, size_t capacity, size_t *written);
/* Finalize a selected local ordinary draft: current tokens, boot, lifetime,
 * then assign actual sequence and HMAC. Never transmit a draft. */
hc_enp_rx_result_t hc_enp_session_finalize(hc_enp_session_t *session,
    const hc_provisioning_t *config,unsigned index,uint64_t now_us,
    uint8_t *packet,size_t capacity,size_t *written);
/* PROBE only when caller explicitly has an active lease/control exchange.
 * At most one outstanding query per peer; after 2 s it may be replaced.
 * Timestamp is local encode time (RTT includes owner queue delay). */
hc_enp_rx_result_t hc_enp_session_probe(hc_enp_session_t *session,
    const hc_provisioning_t *config, unsigned index, uint64_t now_us, bool active,
    uint8_t *packet, size_t capacity, size_t *written);
/* Accept only already authenticated ordinary ingress from receive(). */
hc_enp_rx_result_t hc_enp_session_heartbeat(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_enp_ingress_t *ingress, uint64_t now_us,
    uint8_t *packet, size_t capacity, size_t *written);

/* Authenticate and bind transport/identity before any mutation. Responder
 * INIT/CONFIRM builds CHALLENGE/READY from real cached catalogue summary.
 * Ordinary frames consume their sequence only after all session checks;
 * caller still validates service semantics and permissions before dispatch.
 * Only actual valid application exchanges may refresh last_exchange_us.
 * No command admission here; caller selects active probe scheduling. */
hc_enp_rx_result_t hc_enp_session_receive(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_catalogue_t *catalogue,
    const hc_espnow_rx_t *rx, uint64_t now_us,
    uint8_t *packet, size_t capacity, size_t *written, hc_enp_ingress_t *ingress);

#endif
