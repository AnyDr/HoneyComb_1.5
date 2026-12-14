#include "hc_enp_session.h"

#include <string.h>
#include "esp_random.h"
#include "mbedtls/platform_util.h"

bool hc_enp_random_nonzero(void *data, size_t length)
{
    if (!data || !length || length > ENP_TOKEN_SIZE) return false;
    uint8_t *p = data;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        esp_fill_random(p, length);
        uint8_t bits = 0;
        for (size_t i = 0; i < length; ++i) bits |= p[i];
        if (bits) return true;
    }
    mbedtls_platform_zeroize(p, length);
    return false;
}

bool hc_enp_session_init(hc_enp_session_t *session)
{
    if (!session || session->auth.ready) return false;
    memset(session, 0, sizeof(*session));
    if (!hc_enp_random_nonzero(&session->boot_id, sizeof(session->boot_id))) return false;
    if (enp_auth_init(&session->auth) != ENP_OK) {
        session->boot_id = 0;
        return false;
    }
    return true;
}

void hc_enp_session_deinit(hc_enp_session_t *session)
{
    if (!session) return;
    enp_auth_deinit(&session->auth);
    mbedtls_platform_zeroize(session, sizeof(*session));
}

hc_enp_init_result_t hc_enp_session_challenge(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_espnow_rx_t *rx, uint64_t now_us,
    uint8_t *packet, size_t capacity, size_t *written)
{
    if (!written) return HC_ENP_INIT_ERROR;
    *written = 0;
    if (!session || !session->auth.ready || !session->boot_id || !config || !rx ||
        !packet || config->logical_count > HC_PROVISION_MAX_PEERS ||
        config->physical_count > HC_PROVISION_MAX_PEERS)
        return HC_ENP_INIT_ERROR;
    if (memcmp(rx->destination, config->mac, 6) ||
        rx->received_us > now_us || now_us - rx->received_us >= HC_HELLO_PENDING_US ||
        now_us > UINT64_MAX - HC_HELLO_PENDING_US)
        return HC_ENP_INIT_IGNORED;
    enp_packet_view_t view;
    if (enp_codec_peek(rx->data, rx->length, &view) != ENP_OK ||
        view.header.destination_id != config->device_id)
        return HC_ENP_INIT_IGNORED;
    unsigned index;
    for (index = 0; index < config->logical_count; ++index)
        if (config->logical[index].id == view.header.source_id) break;
    if (index == config->logical_count) return HC_ENP_INIT_IGNORED;
    const hc_logical_peer_t *peer = &config->logical[index];
    if (peer->physical_index >= config->physical_count ||
        memcmp(rx->source, config->physical[peer->physical_index].mac, 6))
        return HC_ENP_INIT_IGNORED;
    /* Untrusted peek selects only the locally provisioned key. Authentication
     * and structural validation precede any pending-state mutation. */
    const enp_result_t auth = enp_auth_decode(&session->auth, peer->key, peer->id,
                                              config->device_id, rx->data, rx->length, &view);
    if (auth == ENP_CRYPTO_ERROR) return HC_ENP_INIT_ERROR;
    if (auth != ENP_OK || view.header.type != ENP_HELLO || view.body[0] != ENP_HELLO_INIT ||
        (view.header.destination_boot && view.header.destination_boot != session->boot_id))
        return HC_ENP_INIT_IGNORED;
    uint64_t tx, receive;
    if (!enp_read_uint(view.body, view.body_length, 33, 2, &tx) ||
        !enp_read_uint(view.body, view.body_length, 35, 2, &receive) ||
        tx < rx->length || receive < ENP_HEADER_SIZE + ENP_TAG_SIZE + HC_HELLO_BODY_SIZE)
        return HC_ENP_INIT_IGNORED;

    hc_hello_pending_t *pending = &session->pending[index];
    if (pending->deadline_us && now_us < pending->deadline_us) {
        if (pending->source_boot != view.header.source_boot ||
            pending->tx_ceiling != tx || pending->rx_ceiling != receive ||
            memcmp(pending->initiator, view.body + 1, ENP_TOKEN_SIZE) ||
            pending->replies >= HC_HELLO_MAX_REPLIES)
            return HC_ENP_INIT_IGNORED;
    } else {
        memset(pending, 0, sizeof(*pending));
        if (!hc_enp_random_nonzero(pending->responder, ENP_TOKEN_SIZE))
            return HC_ENP_INIT_ERROR;
        pending->source_boot = view.header.source_boot;
        pending->deadline_us = now_us + HC_HELLO_PENDING_US;
        pending->tx_ceiling = (uint16_t)tx;
        pending->rx_ceiling = (uint16_t)receive;
        memcpy(pending->initiator, view.body + 1, ENP_TOKEN_SIZE);
    }
    uint8_t body[HC_HELLO_BODY_SIZE] = {ENP_HELLO_CHALLENGE};
    memcpy(body + 1, pending->initiator, ENP_TOKEN_SIZE);
    memcpy(body + 17, pending->responder, ENP_TOKEN_SIZE);
    if (!enp_write_uint(body, sizeof(body), 33, 2, ENP_STANDARD_MAX) ||
        !enp_write_uint(body, sizeof(body), 35, 2, ENP_STANDARD_MAX))
        return HC_ENP_INIT_ERROR;
    const enp_header_t header = {
        .major = ENP_MAJOR, .minor = ENP_MINOR, .type = ENP_HELLO,
        .source_id = config->device_id, .destination_id = peer->id,
        .source_boot = session->boot_id, .destination_boot = pending->source_boot
    };
    if (enp_auth_encode(&session->auth, peer->key, &header, body, sizeof(body),
                        packet, capacity, written) != ENP_OK)
        return HC_ENP_INIT_ERROR;
    ++pending->replies;
    return HC_ENP_INIT_REPLY;
}
