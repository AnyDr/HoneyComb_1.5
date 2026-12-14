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

hc_enp_availability_t hc_enp_session_availability(const hc_enp_peer_session_t *peer, uint64_t now_us)
{
    if (!peer || !peer->source_boot || now_us < peer->last_exchange_us)
        return HC_PEER_UNKNOWN;
    if (!hc_enp_session_current(peer, now_us) ||
        now_us - peer->last_exchange_us >= HC_PEER_OFFLINE_US) return HC_PEER_OFFLINE;
    if (now_us - peer->last_exchange_us >= HC_PEER_STALE_US) return HC_PEER_STALE;
    return HC_PEER_ONLINE;
}

void hc_enp_session_note_exchange(hc_enp_peer_session_t *peer, uint64_t received_us)
{
    if (peer && peer->established && received_us >= peer->last_exchange_us &&
        received_us - peer->last_exchange_us < HC_SESSION_RETENTION_US)
        peer->last_exchange_us = received_us;
}

hc_enp_rx_result_t hc_enp_session_encode(hc_enp_session_t *session,
    const hc_provisioning_t *config, unsigned index, uint64_t now_us, uint8_t type,
    uint8_t *body, size_t body_length, uint8_t *packet, size_t capacity, size_t *written)
{
    if (!written) return HC_ENP_RX_ERROR;
    *written = 0;
    if (!session || !session->auth.ready || !session->boot_id || !config ||
        index >= config->logical_count || index >= HC_PROVISION_MAX_PEERS ||
        !body || body_length < ENP_TOKEN_SIZE || body_length > ENP_BODY_MAX ||
        !packet || type == ENP_HELLO) return HC_ENP_RX_ERROR;
    hc_enp_peer_session_t *peer = &session->peers[index];
    const size_t total = ENP_HEADER_SIZE + ENP_TAG_SIZE + body_length;
    if (!hc_enp_session_current(peer, now_us) || total > peer->rx_ceiling)
        return HC_ENP_RX_IGNORED;
    if (peer->tx_sequence >= UINT32_MAX - 1u) {
        peer->established = false;
        peer->probe_pending = false;
        return HC_ENP_RX_IGNORED;
    }
    memcpy(body, peer->local_is_initiator ? peer->responder : peer->initiator, ENP_TOKEN_SIZE);
    const enp_header_t header = {
        .major = ENP_MAJOR, .minor = ENP_MINOR, .type = type,
        .source_id = config->device_id, .destination_id = config->logical[index].id,
        .source_boot = session->boot_id, .destination_boot = peer->source_boot,
        .sequence = session->defer_tx ? 1u : peer->tx_sequence + 1u
    };
    if (session->defer_tx)
        return enp_codec_prepare(&header,body,body_length,packet,capacity,written)==ENP_OK ?
            HC_ENP_RX_REPLY:HC_ENP_RX_ERROR;
    if (enp_auth_encode(&session->auth, config->logical[index].key, &header,
                        body, body_length, packet, capacity, written) != ENP_OK)
        return HC_ENP_RX_ERROR;
    peer->tx_sequence = header.sequence;
    return HC_ENP_RX_REPLY;
}

hc_enp_rx_result_t hc_enp_session_finalize(hc_enp_session_t *session,
    const hc_provisioning_t *config,unsigned index,uint64_t now_us,
    uint8_t *packet,size_t capacity,size_t *written)
{
    if (!written) return HC_ENP_RX_ERROR;
    const size_t length=*written;
    *written=0;
    if (!session || !session->auth.ready || !session->defer_tx || !config ||
        index>=config->logical_count || index>=HC_PROVISION_MAX_PEERS || !packet ||
        length>capacity) return HC_ENP_RX_ERROR;
    enp_packet_view_t view;
    static const uint8_t unsigned_tag[ENP_TAG_SIZE]={0};
    if (enp_codec_peek(packet,length,&view)!=ENP_OK ||
        view.header.type==ENP_HELLO || view.header.sequence!=1 ||
        view.body_length<ENP_TOKEN_SIZE ||
        memcmp(packet+length-ENP_TAG_SIZE,unsigned_tag,sizeof(unsigned_tag)) ||
        enp_codec_validate(&view)!=ENP_OK) return HC_ENP_RX_ERROR;
    hc_enp_peer_session_t *peer=&session->peers[index];
    if (!hc_enp_session_current(peer,now_us) || length>peer->rx_ceiling ||
        view.header.source_id!=config->device_id ||
        view.header.destination_id!=config->logical[index].id ||
        view.header.source_boot!=session->boot_id ||
        view.header.destination_boot!=peer->source_boot ||
        memcmp(view.body,peer->local_is_initiator?peer->responder:peer->initiator,ENP_TOKEN_SIZE))
        return HC_ENP_RX_IGNORED;
    if (peer->tx_sequence>=UINT32_MAX-1u) {
        peer->established=false; peer->probe_pending=false;
        return HC_ENP_RX_IGNORED;
    }
    uint8_t *body=packet+ENP_HEADER_SIZE;
    const hc_enp_subscription_t *subscription=&peer->subscription;
    uint16_t push_mask=0;
    switch (view.header.type) {
    case ENP_STATE_UPDATE: push_mask=HC_SUB_STATE; break;
    case ENP_SAFETY_EVENT: push_mask=HC_SUB_SAFETY; break;
    case ENP_TELEMETRY: push_mask=HC_SUB_TELEMETRY; break;
    case ENP_DIAGNOSTICS: push_mask=(uint16_t)(1u<<(body[16]-1u)); break;
    case ENP_HEARTBEAT:
        if (body[16]==ENP_HEARTBEAT_PROBE) push_mask=HC_SUB_MASK;
        break;
    default: break;
    }
    if (push_mask && (!(subscription->mask&push_mask) ||
        !subscription->push.armed || subscription->deadline_us<=now_us ||
        !(config->logical[index].permissions&HC_PERMISSION_READ) ||
        hc_enp_session_availability(peer,now_us)==HC_PEER_OFFLINE))
        return HC_ENP_RX_IGNORED;
    const bool arm=view.header.type==ENP_RESPONSE && body[20]==ENP_SUBSCRIPTION_RESULT &&
                   body[21]==ENP_RESPONSE_OK;
    if (view.header.type==ENP_RESPONSE && body[21]==ENP_RESPONSE_OK) {
        uint64_t query;
        if (!enp_read_uint(body,view.body_length,16,4,&query)) return HC_ENP_RX_ERROR;
        if (body[20]==ENP_GET_PERMIT) {
            const hc_enp_permit_t *p=&peer->permit;
            /* Current incident revision remains checked at trusted admission. */
            if (query!=p->query_id || p->status!=ENP_RESPONSE_OK ||
                p->request_id<=peer->command_watermark || p->deadline_us<=now_us ||
                (p->deadline_us-now_us)/1000u==0 ||
                memcmp(body+52,p->token,ENP_TOKEN_SIZE)) return HC_ENP_RX_IGNORED;
            if (!enp_write_uint(body,view.body_length,48,4,(p->deadline_us-now_us)/1000u))
                return HC_ENP_RX_ERROR;
        } else if (body[20]==ENP_GET_SUBSCRIPTIONS || body[20]==ENP_SUBSCRIPTION_RESULT) {
            const hc_enp_subscription_t *s=&peer->subscription;
            if (body[20]==ENP_SUBSCRIPTION_RESULT && query!=s->query_id)
                return HC_ENP_RX_IGNORED;
            const uint64_t remaining=s->mask && s->deadline_us>now_us?
                (s->deadline_us-now_us)/1000u:0;
            if (!enp_write_uint(body,view.body_length,24,2,remaining?s->mask:0) ||
                !enp_write_uint(body,view.body_length,26,4,remaining?HC_SUB_PERIOD_MS:0) ||
                !enp_write_uint(body,view.body_length,30,4,remaining)) return HC_ENP_RX_ERROR;
        }
    }
    enp_header_t header=view.header;
    header.sequence=peer->tx_sequence+1u;
    if (enp_auth_encode(&session->auth,config->logical[index].key,&header,body,
                        view.body_length,packet,capacity,written)!=ENP_OK) return HC_ENP_RX_ERROR;
    peer->tx_sequence=header.sequence;
    if (arm && subscription->mask && subscription->deadline_us>now_us)
        peer->subscription.push.armed=true;
    return HC_ENP_RX_REPLY;
}

hc_enp_rx_result_t hc_enp_session_probe(hc_enp_session_t *session,
    const hc_provisioning_t *config, unsigned index, uint64_t now_us, bool active,
    uint8_t *packet, size_t capacity, size_t *written)
{
    if (!written) return HC_ENP_RX_ERROR;
    *written = 0;
    if (!session || !config || index >= config->logical_count ||
        index >= HC_PROVISION_MAX_PEERS) return HC_ENP_RX_ERROR;
    hc_enp_peer_session_t *peer = &session->peers[index];
    if (!active || !hc_enp_session_current(peer, now_us) ||
        hc_enp_session_availability(peer, now_us) == HC_PEER_OFFLINE)
        return HC_ENP_RX_IGNORED;
    if (peer->probe_query && (now_us < peer->last_probe_us ||
        now_us - peer->last_probe_us < HC_HEARTBEAT_INTERVAL_US))
        return HC_ENP_RX_IGNORED;
    if (peer->probe_query >= UINT32_MAX - 1u) {
        peer->established = false;
        peer->probe_pending = false;
        return HC_ENP_RX_IGNORED;
    }
    uint8_t body[29] = {0};
    body[16] = ENP_HEARTBEAT_PROBE;
    if (!enp_write_uint(body, sizeof(body), 17, 4, peer->probe_query + 1u) ||
        !enp_write_uint(body, sizeof(body), 21, 8, now_us)) return HC_ENP_RX_ERROR;
    const hc_enp_rx_result_t result = hc_enp_session_encode(session, config, index, now_us,
        ENP_HEARTBEAT, body, sizeof(body), packet, capacity, written);
    if (result == HC_ENP_RX_REPLY) {
        ++peer->probe_query;
        peer->last_probe_us = now_us;
        peer->probe_pending = true;
    }
    return result;
}

hc_enp_rx_result_t hc_enp_session_heartbeat(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_enp_ingress_t *ingress, uint64_t now_us,
    uint8_t *packet, size_t capacity, size_t *written)
{
    if (!written) return HC_ENP_RX_ERROR;
    *written = 0;
    if (!session || !config || !ingress || ingress->peer_index >= config->logical_count ||
        ingress->peer_index >= HC_PROVISION_MAX_PEERS || ingress->received_us > now_us)
        return HC_ENP_RX_ERROR;
    const enp_packet_view_t *view = &ingress->view;
    if (view->header.type != ENP_HEARTBEAT || view->body_length != 29 || !view->body)
        return HC_ENP_RX_IGNORED;
    hc_enp_peer_session_t *peer = &session->peers[ingress->peer_index];
    if (!hc_enp_session_current(peer, now_us) ||
        view->header.sequence != peer->rx_sequence ||
        view->header.source_boot != peer->source_boot ||
        view->header.destination_boot != session->boot_id)
        return HC_ENP_RX_IGNORED;
    uint64_t query;
    if (!enp_read_uint(view->body, view->body_length, 17, 4, &query))
        return HC_ENP_RX_ERROR;
    if (view->body[16] == ENP_HEARTBEAT_PROBE) {
        uint8_t body[29] = {0};
        body[16] = ENP_HEARTBEAT_REPLY;
        if (!enp_write_uint(body, sizeof(body), 17, 4, query) ||
            !enp_write_uint(body, sizeof(body), 21, 8, now_us)) return HC_ENP_RX_ERROR;
        const hc_enp_rx_result_t result = hc_enp_session_encode(session, config,
            ingress->peer_index, now_us, ENP_HEARTBEAT, body, sizeof(body),
            packet, capacity, written);
        if (result == HC_ENP_RX_REPLY)
            hc_enp_session_note_exchange(peer, ingress->received_us);
        return result;
    }
    if (view->body[16] != ENP_HEARTBEAT_REPLY || !peer->probe_pending ||
        query != peer->probe_query || ingress->received_us < peer->last_probe_us ||
        ingress->received_us - peer->last_probe_us >= HC_HEARTBEAT_INTERVAL_US)
        return HC_ENP_RX_IGNORED;
    const uint64_t rtt = ingress->received_us - peer->last_probe_us;
    if (peer->rtt_count < UINT64_MAX && rtt <= UINT64_MAX - peer->rtt_sum_us) {
        if (!peer->rtt_count || rtt < peer->rtt_min_us) peer->rtt_min_us = rtt;
        if (!peer->rtt_count || rtt > peer->rtt_max_us) peer->rtt_max_us = rtt;
        ++peer->rtt_count;
        peer->rtt_sum_us += rtt;
        peer->rtt_last_us = ingress->received_us;
    }
    peer->probe_pending = false;
    hc_enp_session_note_exchange(peer, ingress->received_us);
    return HC_ENP_RX_HANDLED;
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

/* Observational counters only; a rejected frame cannot change admission or
 * refresh liveness. Keep RSSI only from accepted authenticated ingress. */
static void count(uint64_t *n)
{ if (*n != UINT64_MAX) ++*n; }

static void note_signal(hc_enp_session_t *session,unsigned index,const hc_espnow_rx_t *rx)
{
    hc_enp_peer_signal_t *s=&session->metrics.signals[index];
    if (rx->rssi_valid && (!s->valid || rx->received_us>=s->received_us))
        *s=(hc_enp_peer_signal_t){.valid=true,.dbm=rx->rssi_dbm,.received_us=rx->received_us};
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
    if (memcmp(rx->destination, config->mac, 6)) {
        count(&session->metrics.unauthorized);
        return HC_ENP_RX_IGNORED;
    }
    if (rx->received_us > now_us || now_us - rx->received_us >= HC_HELLO_PENDING_US) {
        count(&session->metrics.invalid);
        return HC_ENP_RX_IGNORED;
    }
    enp_packet_view_t view;
    if (enp_codec_peek(rx->data, rx->length, &view) != ENP_OK) {
        count(&session->metrics.invalid);
        return HC_ENP_RX_IGNORED;
    }
    if (view.header.destination_id != config->device_id) {
        count(&session->metrics.unauthorized);
        return HC_ENP_RX_IGNORED;
    }
    unsigned index;
    for (index = 0; index < config->logical_count; ++index)
        if (config->logical[index].id == view.header.source_id) break;
    if (index == config->logical_count) {
        count(&session->metrics.unauthorized);
        return HC_ENP_RX_IGNORED;
    }
    const hc_logical_peer_t *peer = &config->logical[index];
    if (peer->physical_index >= config->physical_count ||
        memcmp(rx->source, config->physical[peer->physical_index].mac, 6)) {
        count(&session->metrics.unauthorized);
        return HC_ENP_RX_IGNORED;
    }
    /* Untrusted peek selects only the locally provisioned key. Authentication
     * and structural validation precede any session-state mutation. */
    const enp_result_t auth = enp_auth_decode(&session->auth, peer->key, peer->id,
                                              config->device_id, rx->data, rx->length, &view);
    if (auth == ENP_CRYPTO_ERROR) return HC_ENP_RX_ERROR;
    if (auth != ENP_OK) {
        if (auth == ENP_AUTH_FAILED) count(&session->metrics.auth_failed);
        else count(&session->metrics.invalid);
        return HC_ENP_RX_IGNORED;
    }
    if (view.header.type == ENP_HELLO) {
        const hc_enp_rx_result_t result=hello(session, config, catalogue, index, &view, rx->length,
                                            now_us, packet, capacity, written);
        if (result==HC_ENP_RX_REPLY) note_signal(session,index,rx);
        /* Bounded HELLO retries/expired challenges are not ordinary replay. */
        return result;
    }

    hc_enp_peer_session_t *installed = &session->peers[index];
    if (!hc_enp_session_current(installed, now_us) ||
        view.header.source_boot != installed->source_boot ||
        view.header.destination_boot != session->boot_id ||
        rx->length > installed->tx_ceiling ||
        memcmp(view.body, installed->local_is_initiator ? installed->initiator : installed->responder,
               ENP_TOKEN_SIZE) || view.header.sequence == UINT32_MAX) {
        count(&session->metrics.invalid);
        return HC_ENP_RX_IGNORED;
    }
    if (view.header.sequence <= installed->rx_sequence) {
        count(&session->metrics.replay);
        return HC_ENP_RX_IGNORED;
    }
    installed->rx_sequence = view.header.sequence;
    note_signal(session,index,rx);
    ingress->peer_index = index;
    ingress->received_us = rx->received_us;
    ingress->view = view;
    return HC_ENP_RX_ORDINARY;
}
