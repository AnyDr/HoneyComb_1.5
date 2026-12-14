#ifndef HC_PROVISIONING_H
#define HC_PROVISIONING_H

#include "hc_espnow_transport.h"

enum {
    HC_PROVISION_MAX_PEERS = 6, HC_PROVISION_MAX_NAME = 48,
    HC_PROVISION_MAX_SIZE = 479,
    HC_ROLE_EXECUTOR = 1, HC_ROLE_CONTROLLER = 2,
    HC_PERMISSION_READ = 1, HC_PERMISSION_CONTROL = 2,
    HC_PERMISSION_MANUAL_RECOVERY = 4, HC_PERMISSION_CONFIGURATION = 8
};

typedef struct {
    uint64_t id;
    uint8_t physical_index, role, permissions;
    uint8_t key[ENP_KEY_SIZE];
} hc_logical_peer_t;

typedef struct {
    uint64_t device_id;
    uint16_t device_type;
    uint8_t mac[HC_ESPNOW_MAC_SIZE], pmk[HC_ESPNOW_RADIO_KEY_SIZE];
    uint8_t role, physical_count, logical_count;
    char name[HC_PROVISION_MAX_NAME + 1];
    hc_espnow_peer_t physical[HC_PROVISION_MAX_PEERS];
    hc_logical_peer_t logical[HC_PROVISION_MAX_PEERS];
} hc_provisioning_t;

/* Explicit binary schema; never cast stored bytes to a native C struct.
 * Decode failure clears all output credentials. */
bool hc_provisioning_decode(const uint8_t *data, size_t length,
                            const uint8_t expected_mac[HC_ESPNOW_MAC_SIZE],
                            hc_provisioning_t *out);
/* Read-only NVS. ESP_ERR_NOT_FOUND means missing namespace/key only.
 * Never erase, rewrite, print or synthesize credentials. */
esp_err_t hc_provisioning_load(hc_provisioning_t *out);
/* Factory-derived STA MAC; no radio activation needed. */
esp_err_t hc_provisioning_read_mac(uint8_t mac[HC_ESPNOW_MAC_SIZE]);
void hc_provisioning_clear(hc_provisioning_t *out);
/* SDK copies radio credentials; keep only physical MACs and logical keys. */
void hc_provisioning_clear_radio_keys(hc_provisioning_t *out);

#endif
