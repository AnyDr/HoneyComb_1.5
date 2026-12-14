#ifndef ENP_AUTH_H
#define ENP_AUTH_H

#include "enp_codec.h"
#include "mbedtls/md.h"

/* Single owner, no concurrent use or copying. Initialize once on fresh storage;
 * deinit on shutdown. Mbed TLS may allocate bounded context at init. */
typedef struct {
    mbedtls_md_context_t md;
    bool ready;
} enp_auth_t;

enp_result_t enp_auth_init(enp_auth_t *auth);
void enp_auth_deinit(enp_auth_t *auth);

/* Authenticate an already bounded packet with a provisioned 32-byte pair key.
 * This alone does not establish identity, permissions or a current session. */
enp_result_t enp_auth_verify(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE],
                             const uint8_t *packet, size_t length);

/* Caller selects key only from explicit source/destination + transport binding.
 * On success view borrows the packet; on ANY failure view is cleared.
 * Session/token equality, replay and authorization remain mandatory upstream. */
enp_result_t enp_auth_decode(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE],
                             uint64_t expected_source, uint64_t expected_destination,
                             const uint8_t *packet, size_t length, enp_packet_view_t *view);

enp_result_t enp_auth_encode(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE],
                             const enp_header_t *header,
                             const uint8_t *body, size_t body_length,
                             uint8_t *packet, size_t capacity, size_t *written);

#endif
