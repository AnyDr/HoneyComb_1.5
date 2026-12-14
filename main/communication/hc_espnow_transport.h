#ifndef HC_ESPNOW_TRANSPORT_H
#define HC_ESPNOW_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "enp_protocol.h"

enum { HC_ESPNOW_MAC_SIZE = 6, HC_ESPNOW_RADIO_KEY_SIZE = 16 };

typedef enum {
    HC_ESPNOW_DISABLED = 0, HC_ESPNOW_INITIALIZING, HC_ESPNOW_READY,
    HC_ESPNOW_STOPPING, HC_ESPNOW_STOPPED, HC_ESPNOW_FAILED
} hc_espnow_state_t;

typedef enum {
    HC_ESPNOW_STAGE_NONE = 0, HC_ESPNOW_STAGE_CONFIG, HC_ESPNOW_STAGE_QUEUE,
    HC_ESPNOW_STAGE_NVS, HC_ESPNOW_STAGE_NETIF, HC_ESPNOW_STAGE_EVENT_LOOP,
    HC_ESPNOW_STAGE_WIFI_INIT, HC_ESPNOW_STAGE_WIFI_CONFIG,
    HC_ESPNOW_STAGE_WIFI_START, HC_ESPNOW_STAGE_RADIO_CONFIG,
    HC_ESPNOW_STAGE_NOW_INIT, HC_ESPNOW_STAGE_PMK, HC_ESPNOW_STAGE_PEERS,
    HC_ESPNOW_STAGE_CALLBACKS
} hc_espnow_stage_t;

typedef struct {
    uint8_t mac[HC_ESPNOW_MAC_SIZE];
    uint8_t lmk[HC_ESPNOW_RADIO_KEY_SIZE];
} hc_espnow_peer_t;

/* Copied RX data; radio metadata is NOT application authentication. */
typedef struct {
    uint64_t received_us;
    uint16_t length;
    uint8_t source[HC_ESPNOW_MAC_SIZE], destination[HC_ESPNOW_MAC_SIZE];
    int8_t rssi_dbm;
    bool rssi_valid;
    uint8_t data[ENP_STANDARD_MAX];
} hc_espnow_rx_t;

typedef enum {
    HC_ESPNOW_MAC_SUCCESS = 0, HC_ESPNOW_MAC_FAIL,
    HC_ESPNOW_TX_TIMEOUT, HC_ESPNOW_TX_UNCERTAIN
} hc_espnow_tx_outcome_t;

typedef struct {
    uint64_t submitted_us, completed_us;
    uint8_t destination[HC_ESPNOW_MAC_SIZE];
    hc_espnow_tx_outcome_t outcome;
} hc_espnow_completion_t;

typedef struct {
    hc_espnow_state_t state;
    hc_espnow_stage_t failed_stage;
    esp_err_t last_error, cleanup_error;
    bool radio_config_valid, init_heap_valid, stop_heap_valid, tx_latency_valid;
    bool rx_time_valid, tx_time_valid, tx_locked, tx_in_flight, completion_pending;
    /* Acquired radio handles cleaned, not proof of SDK internal quiescence. */
    bool cleanup_complete;
    bool power_save_disabled;
    char country_code[3];
    uint8_t mac[HC_ESPNOW_MAC_SIZE], channel, bandwidth_mhz;
    uint8_t registered_peers, encrypted_peers;
    uint8_t rx_capacity, rx_occupancy, rx_high_water;
    uint32_t version;
    uint64_t rx_callbacks, rx_enqueued, rx_invalid, rx_rejected, rx_drops;
    uint64_t tx_submitted, tx_mac_success, tx_mac_fail, tx_sdk_errors;
    uint64_t tx_timeouts, tx_unexpected_callbacks, tx_late_callbacks;
    uint64_t last_rx_us, last_tx_us, last_tx_latency_us, max_tx_latency_us;
    size_t internal_before, internal_after_init, internal_after_stop;
    size_t dma_before, dma_after_init, dma_after_stop;
} hc_espnow_diagnostics_t;

/* Single owner (future HC_Communication), task context only. One start
 * attempt per boot; credentials supplied by caller, never defaulted/logged.
 * Caller owns and wipes its credentials. No logical identity/admission here.
 * Owner must remain alive through stop success; on uncertain cleanup retain
 * it until reset. Static callback storage survives until reset in all cases.
 * Callback notifications are wake hints on task notification index 0. */
esp_err_t hc_espnow_start(const uint8_t pmk[HC_ESPNOW_RADIO_KEY_SIZE],
                          const hc_espnow_peer_t *peers, size_t count);
/* No blocking wait or retry. A successful submission requires exactly one
 * retained completion; consume it before the next submission. MAC outcome
 * is not ENP receipt/execution. Payload may be reused after return. */
esp_err_t hc_espnow_send(const uint8_t destination[HC_ESPNOW_MAC_SIZE],
                         const uint8_t *data, size_t length);
bool hc_espnow_receive(hc_espnow_rx_t *record);
bool hc_espnow_take_completion(hc_espnow_completion_t *completion);
/* Owner services the deadline at least every 50 ms; callbacks also check it. */
esp_err_t hc_espnow_service(void);
/* Pending TX must complete or time out before explicit stop; no restart.
 * Persistent SDK services (NVS, netif, default event loop) retained. */
esp_err_t hc_espnow_stop(void);
bool hc_espnow_get_diagnostics(hc_espnow_diagnostics_t *copy);

#endif
