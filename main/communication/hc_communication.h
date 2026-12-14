#ifndef HC_COMMUNICATION_H
#define HC_COMMUNICATION_H

#include "hc_espnow_transport.h"

/* Owner-only interfaces. Call init exactly once during PREPARE, before
 * RELEASE. Service/enqueue require operational RELEASE. An absent
 * configuration (NULL/NULL/0) is NOT_INITIALIZED, not radio readiness.
 * Credentials are caller-owned; the task entry reads the versioned NVS record.
 * Init success means the service owner is initialized, not RF availability. */
bool hc_communication_init(const uint8_t pmk[HC_ESPNOW_RADIO_KEY_SIZE],
                           const hc_espnow_peer_t *peers, size_t count);
/* Already prepared opaque packet. Current producers: HELLO, heartbeat and catalogue replies.
 * Copies data, bounded FIFO; acceptance is not submission/delivery. */
esp_err_t hc_communication_enqueue(const uint8_t destination[HC_ESPNOW_MAC_SIZE],
                                   const uint8_t *packet, size_t length);
/* One finite service pass, including owner diagnostic publication.
 * Authenticated HELLO/heartbeat, catalogue read and peer diagnostics; no command admission. */
bool hc_communication_service(void);

#endif
