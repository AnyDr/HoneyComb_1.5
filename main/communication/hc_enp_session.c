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

bool hc_enp_session_current(const hc_enp_peer_session_t *peer, uint64_t now_us)
{
    return peer && peer->established && now_us >= peer->last_exchange_us &&
           now_us - peer->last_exchange_us < HC_SESSION_RETENTION_US;
}

static bool matches(uint64_t source_boot, uint16_t tx, uint16_t rx,
                    const uint8_t initiator[ENP_TOKEN_SIZE],
                    const uint8_t responder[ENP_TOKEN_SIZE],
                    const enp_packet_view_t *view, uint64_t offered_tx, uint64_t offered_rx)
{
    return source_boot == view->header.source_boot && tx == offered_tx && rx == offered_rx &&
           !memcmp(initiator, view->body + 1, ENP_TOKEN_SIZE) &&
           !memcmp(responder, view->body + 17, ENP_TOKEN_SIZE);
}

static hc_enp_rx_result_t hello(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_catalogue_t *catalogue,
    unsigned index, const enp_packet_view_t *view, size_t received_length,
    uint64_t now_us, uint8_t *packet, size_t capacity, size_t *written)
{
    const hc_logical_peer_t *peer = &config->logical[index];
    hc_hello_pending_t *pending = &session->pending[index];
    hc_enp_peer_session_t *installed = &session->peers[index];
    const uint8_t stage = view->body[0];
    const bool read = (peer->permissions & HC_PERMISSION_READ) != 0;
    const size_t summary_length = read ? HC_CATALOGUE_SUMMARY_SIZE : 1u;
    const size_t ready_length = ENP_HEADER_SIZE + ENP_TAG_SIZE + HC_HELLO_BODY_SIZE + summary_length;
    uint64_t tx, receive;
    if ((stage != ENP_HELLO_INIT && stage != ENP_HELLO_CONFIRM) ||
        (view->header.destination_boot && view->header.destination_boot != session->boot_id) ||
        !enp_read_uint(view->body, view->body_length, 33, 2, &tx) ||
        !enp_read_uint(view->body, view->body_length, 35, 2, &receive) ||
        tx < received_length || receive < ready_length)
        return HC_ENP_RX_IGNORED;

    uint8_t body[HC_HELLO_BODY_SIZE + HC_CATALOGUE_SUMMARY_SIZE] = {0};
    size_t body_length = HC_HELLO_BODY_SIZE;
    bool new_session = false;
    if (stage == ENP_HELLO_INIT) {
        /* Replayed INIT of an existing session cannot replace it. A genuinely
         * new INIT may create a pending challenge while old tokens stay valid. */
        if (hc_enp_session_current(installed, now_us) &&
            installed->source_boot == view->header.source_boot &&
            !memcmp(installed->initiator, view->body + 1, ENP_TOKEN_SIZE))
            return HC_ENP_RX_IGNORED;
        if (pending->deadline_us && now_us < pending->deadline_us) {
            if (pending->source_boot != view->header.source_boot ||
                pending->tx_ceiling != tx || pending->rx_ceiling != receive ||
                memcmp(pending->initiator, view->body + 1, ENP_TOKEN_SIZE) ||
                pending->replies >= HC_HELLO_MAX_REPLIES)
                return HC_ENP_RX_IGNORED;
        } else {
            memset(pending, 0, sizeof(*pending));
            if (now_us > UINT64_MAX - HC_HELLO_PENDING_US ||
                !hc_enp_random_nonzero(pending->responder, ENP_TOKEN_SIZE))
                return HC_ENP_RX_ERROR;
            pending->source_boot = view->header.source_boot;
            pending->deadline_us = now_us + HC_HELLO_PENDING_US;
            pending->tx_ceiling = (uint16_t)tx;
            pending->rx_ceiling = (uint16_t)receive;
            memcpy(pending->initiator, view->body + 1, ENP_TOKEN_SIZE);
        }
        body[0] = ENP_HELLO_CHALLENGE;
        memcpy(body + 1, pending->initiator, ENP_TOKEN_SIZE);
        memcpy(body + 17, pending->responder, ENP_TOKEN_SIZE);
    } else {
        const bool duplicate = hc_enp_session_current(installed, now_us) &&
            matches(installed->source_boot, installed->tx_ceiling, installed->rx_ceiling,
                    installed->initiator, installed->responder, view, tx, receive);
        if (!duplicate) {
            if (!pending->deadline_us || now_us >= pending->deadline_us ||
                !matches(pending->source_boot, pending->tx_ceiling, pending->rx_ceiling,
                         pending->initiator, pending->responder, view, tx, receive))
                return HC_ENP_RX_IGNORED;
            new_session = true;
        }
        if (read && (!catalogue || !catalogue->ready ||
                     catalogue->summary[0] != HC_CATALOGUE_COUNT)) return HC_ENP_RX_ERROR;
        body[0] = ENP_HELLO_READY;
        memcpy(body + 1, view->body + 1, 2u * ENP_TOKEN_SIZE);
        if (read) memcpy(body + HC_HELLO_BODY_SIZE, catalogue->summary, summary_length);
        else body[HC_HELLO_BODY_SIZE] = 0;
        body_length += summary_length;
    }
    if (!enp_write_uint(body, body_length, 33, 2, ENP_STANDARD_MAX) ||
        !enp_write_uint(body, body_length, 35, 2, ENP_STANDARD_MAX))
        return HC_ENP_RX_ERROR;
    const enp_header_t header = {
        .major = ENP_MAJOR, .minor = ENP_MINOR, .type = ENP_HELLO,
        .source_id = config->device_id, .destination_id = peer->id,
        .source_boot = session->boot_id, .destination_boot = view->header.source_boot
    };
    if (enp_auth_encode(&session->auth, peer->key, &header, body, body_length,
                        packet, capacity, written) != ENP_OK)
        return HC_ENP_RX_ERROR;

    if (stage == ENP_HELLO_INIT) ++pending->replies;
    else if (new_session) {
        /* Commit only after authenticated CONFIRM and successful READY encode.
         * Lost READY is recoverable by duplicate CONFIRM, with no reset. */
        const uint32_t watermark = installed->source_boot == pending->source_boot ?
                                   installed->command_watermark : 0;
        *installed = (hc_enp_peer_session_t){
            .established = true, .source_boot = pending->source_boot,
            .last_exchange_us = now_us, .tx_ceiling = pending->tx_ceiling,
            .rx_ceiling = pending->rx_ceiling, .command_watermark = watermark
        };
        memcpy(installed->initiator, pending->initiator, ENP_TOKEN_SIZE);
        memcpy(installed->responder, pending->responder, ENP_TOKEN_SIZE);
        mbedtls_platform_zeroize(pending, sizeof(*pending));
    }
    return HC_ENP_RX_REPLY;
}

hc_enp_rx_result_t hc_enp_session_receive(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_catalogue_t *catalogue,
    const hc_espnow_rx_t *rx, uint64_t now_us,
    uint8_t *packet, size_t capacity, size_t *written, hc_enp_ingress_t *ingress)
{
    if (!written || !ingress) return HC_ENP_RX_ERROR;
    *written = 0;
    memset(ingress, 0, sizeof(*ingress));
    if (!session || !session->auth.ready || !session->boot_id || !config || !rx ||
        !packet || config->logical_count > HC_PROVISION_MAX_PEERS ||
        config->physical_count > HC_PROVISION_MAX_PEERS)
        return HC_ENP_RX_ERROR;
    if (memcmp(rx->destination, config->mac, 6) ||
        rx->received_us > now_us || now_us - rx->received_us >= HC_HELLO_PENDING_US)
        return HC_ENP_RX_IGNORED;
    enp_packet_view_t view;
    if (enp_codec_peek(rx->data, rx->length, &view) != ENP_OK ||
        view.header.destination_id != config->device_id)
        return HC_ENP_RX_IGNORED;
    unsigned index;
    for (index = 0; index < config->logical_count; ++index)
        if (config->logical[index].id == view.header.source_id) break;
    if (index == config->logical_count) return HC_ENP_RX_IGNORED;
    const hc_logical_peer_t *peer = &config->logical[index];
    if (peer->physical_index >= config->physical_count ||
        memcmp(rx->source, config->physical[peer->physical_index].mac, 6))
        return HC_ENP_RX_IGNORED;
    /* Untrusted peek selects only the locally provisioned key. Authentication
     * and structural validation precede any session-state mutation. */
    const enp_result_t auth = enp_auth_decode(&session->auth, peer->key, peer->id,
                                              config->device_id, rx->data, rx->length, &view);
    if (auth == ENP_CRYPTO_ERROR) return HC_ENP_RX_ERROR;
    if (auth != ENP_OK) return HC_ENP_RX_IGNORED;
    if (view.header.type == ENP_HELLO)
        return hello(session, config, catalogue, index, &view, rx->length, now_us,
                     packet, capacity, written);

    hc_enp_peer_session_t *installed = &session->peers[index];
    if (!hc_enp_session_current(installed, now_us) ||
        view.header.source_boot != installed->source_boot ||
        view.header.destination_boot != session->boot_id ||
        rx->length > installed->tx_ceiling ||
        memcmp(view.body, installed->responder, ENP_TOKEN_SIZE) ||
        view.header.sequence <= installed->rx_sequence)
        return HC_ENP_RX_IGNORED;
    installed->rx_sequence = view.header.sequence;
    ingress->peer_index = index;
    ingress->view = view;
    return HC_ENP_RX_ORDINARY;
}
