/* Verification-only ENP initiator. One owner, one outstanding transaction.
 * Isolated STANDBY command/subscription checks: no ON, recovery or UI. */
#include <inttypes.h>
#include <string.h>
#include "esp_log.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hc_enp_session.h"

static const char *TAG = "TEST_PEER";
static hc_provisioning_t config;
static hc_enp_session_t session;
static bool transport_ok;
static uint32_t query_id, mac_success, mac_fail;
static uint8_t summary[HC_CATALOGUE_SUMMARY_SIZE];
/* Test-only observer. One bounded heartbeat reply; never a second in-flight
 * SDK TX. Unexpected authenticated pushes fail the isolated fixture. */
static bool observe_push,subscription_ok=true,quiet_push;
static uint16_t allowed_mask,diag_complete,telemetry_next,diag_next[11];
static unsigned state_updates,safety_updates,heartbeat_probes,telemetry_cycles,metric_pages;
static uint8_t heartbeat_packet[ENP_STANDARD_MAX];
static size_t heartbeat_length;
static bool validate_push_page(uint8_t type,const uint8_t *page,size_t size);

typedef struct {
    uint8_t type, kind;
    uint32_t query;
    uint64_t boot;
    uint16_t tx, rx;
    const uint8_t *tokens;
} expectation_t;
typedef struct {
    enp_header_t header;
    size_t length;
    uint64_t received_us;
    uint8_t body[ENP_BODY_MAX];
} answer_t;

static uint64_t now(void) { return (uint64_t)esp_timer_get_time(); }
static hc_enp_peer_session_t *peer(void) { return &session.peers[0]; }
static const uint8_t *lamp_mac(void)
{ return config.physical[config.logical[0].physical_index].mac; }

static void retain_owner(void)
{
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}

static bool consume_push(const hc_espnow_rx_t *rx)
{
    if (!observe_push || memcmp(rx->source,lamp_mac(),6) ||
        memcmp(rx->destination,config.mac,6)) return false;
    enp_packet_view_t view;
    if (enp_codec_peek(rx->data,rx->length,&view)!=ENP_OK) return false;
    const uint8_t type=view.header.type;
    const bool probe=type==ENP_HEARTBEAT && view.body_length==29 &&
        view.body[16]==ENP_HEARTBEAT_PROBE;
    if (!probe && type!=ENP_STATE_UPDATE && type!=ENP_SAFETY_EVENT &&
        type!=ENP_TELEMETRY && type!=ENP_DIAGNOSTICS) return false;
    size_t written=0;
    hc_enp_ingress_t ingress;
    uint8_t unused[ENP_STANDARD_MAX];
    hc_enp_rx_result_t r=hc_enp_session_receive(&session,&config,NULL,rx,now(),
        unused,sizeof(unused),&written,&ingress);
    if (r==HC_ENP_RX_ERROR) transport_ok=false;
    if (r!=HC_ENP_RX_ORDINARY) return true; /* old-session/invalid packet */
    view=ingress.view;
    const uint8_t *b=view.body+16;
    uint64_t valid,gen,revision;
    bool ok=!quiet_push;
    if (probe) {
        ok=ok && allowed_mask && !heartbeat_length;
        if (ok) {
            r=hc_enp_session_heartbeat(&session,&config,&ingress,now(),
                heartbeat_packet,sizeof(heartbeat_packet),&heartbeat_length);
            ok=r==HC_ENP_RX_REPLY && heartbeat_length;
            if (ok) ++heartbeat_probes;
        }
    } else if (type==ENP_STATE_UPDATE) {
        ok=ok && (allowed_mask&HC_SUB_STATE) &&
            enp_read_uint(b,ENP_STATE_SIZE,20,2,&valid) && (valid&16u) &&
            !(valid&8u) && !b[26] &&
            enp_read_uint(b,ENP_STATE_SIZE,35,4,&gen) && !gen &&
            (!(valid&1u) || (b[22]==2 && !b[23] && b[24]==1 && b[25]==2));
        if (ok) ++state_updates;
    } else if (type==ENP_SAFETY_EVENT) {
        ok=ok && (allowed_mask&HC_SUB_SAFETY) &&
            b[0]==ENP_SAFETY_CURRENT &&
            enp_read_uint(b+1,ENP_SAFETY_SIZE,32,2,&valid) && (valid&1u) &&
            enp_read_uint(b+1,ENP_SAFETY_SIZE,20,4,&gen) && !gen &&
            enp_read_uint(b+1,ENP_SAFETY_SIZE,24,8,&revision) && !revision &&
            !b[35] && !b[49];
        if (ok) ++safety_updates;
    } else ok=ok && validate_push_page(type,b,view.body_length-16);
    if (!ok) {
        ESP_LOGE(TAG,"Unexpected/invalid authenticated push type=%u quiet=%d mask=%04x",
            (unsigned)type,quiet_push,(unsigned)allowed_mask);
        subscription_ok=false;
    } else hc_enp_session_note_exchange(peer(),rx->received_us);
    return true;
}

/* Called only after a transaction's MAC completion, or while idle. */
static bool flush_heartbeat(void)
{
    if (!heartbeat_length) return transport_ok && subscription_ok;
    const size_t length=heartbeat_length;
    heartbeat_length=0;
    if (hc_espnow_send(lamp_mac(),heartbeat_packet,length)!=ESP_OK)
        return subscription_ok=false;
    const uint64_t deadline=now()+HC_HELLO_STAGE_US*2u;
    while (now()<deadline && transport_ok && subscription_ok) {
        if (hc_espnow_service()!=ESP_OK) { transport_ok=false; break; }
        hc_espnow_completion_t completion;
        if (hc_espnow_take_completion(&completion)) {
            if (completion.outcome==HC_ESPNOW_MAC_SUCCESS) { ++mac_success; return true; }
            ++mac_fail;
            return subscription_ok=false;
        }
        hc_espnow_rx_t rx;
        for (unsigned i=0;i<8 && hc_espnow_receive(&rx);++i) (void)consume_push(&rx);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    transport_ok=false;
    return false;
}

static bool idle_until(uint64_t deadline)
{
    while (transport_ok && now() < deadline) {
        if (hc_espnow_service() != ESP_OK) { transport_ok = false; break; }
        hc_espnow_rx_t rx;
        for (unsigned i = 0; i < 8 && hc_espnow_receive(&rx); ++i) (void)consume_push(&rx);
        if (!flush_heartbeat()) return false;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return transport_ok && subscription_ok;
}

static bool match(const expectation_t *expected, const hc_espnow_rx_t *rx,
                  answer_t *answer)
{
    enp_packet_view_t view;
    if (memcmp(rx->source, lamp_mac(), 6) || memcmp(rx->destination, config.mac, 6))
        return false;
    if (expected->type == ENP_HELLO) {
        enp_result_t result = enp_auth_decode(&session.auth, config.logical[0].key,
            config.logical[0].id, config.device_id, rx->data, rx->length, &view);
        if (result == ENP_CRYPTO_ERROR) transport_ok = false;
        if (result != ENP_OK || view.header.type != ENP_HELLO ||
            view.header.destination_boot != session.boot_id ||
            view.body[0] != expected->kind ||
            memcmp(view.body + 1, expected->tokens, ENP_TOKEN_SIZE)) return false;
        uint64_t tx, receive;
        if (!enp_read_uint(view.body, view.body_length, 33, 2, &tx) ||
            !enp_read_uint(view.body, view.body_length, 35, 2, &receive) ||
            tx < rx->length || receive < 97) return false;
        if (expected->kind == ENP_HELLO_READY &&
            (view.header.source_boot != expected->boot ||
             tx != expected->tx || receive != expected->rx ||
             memcmp(view.body + 17, expected->tokens + 16, ENP_TOKEN_SIZE) ||
             view.body_length != HC_HELLO_BODY_SIZE + HC_CATALOGUE_SUMMARY_SIZE ||
             view.body[37] != HC_CATALOGUE_COUNT)) return false;
    } else {
        /* Unsolicited subscribed messages are handled separately before
         * matching the one outstanding application transaction. */
        if (enp_codec_peek(rx->data, rx->length, &view) != ENP_OK ||
            view.header.type != expected->type) return false;
        uint8_t unused[ENP_STANDARD_MAX];
        size_t written;
        hc_enp_ingress_t ingress;
        hc_enp_rx_result_t result = hc_enp_session_receive(&session, &config, NULL,
            rx, now(), unused, sizeof(unused), &written, &ingress);
        if (result == HC_ENP_RX_ERROR) transport_ok = false;
        if (result != HC_ENP_RX_ORDINARY) return false;
        view = ingress.view;
        uint64_t query;
        if (expected->type == ENP_HEARTBEAT) {
            if (view.body[16] != ENP_HEARTBEAT_REPLY ||
                !enp_read_uint(view.body, view.body_length, 17, 4, &query) ||
                query != expected->query) return false;
            result = hc_enp_session_heartbeat(&session, &config, &ingress,
                now(), unused, sizeof(unused), &written);
            if (result == HC_ENP_RX_ERROR) transport_ok = false;
            if (result != HC_ENP_RX_HANDLED) return false;
        } else {
            uint64_t kind;
            const size_t width=expected->type==ENP_COMMAND_ACK?2:1;
            if (!enp_read_uint(view.body,view.body_length,20,width,&kind) ||
                kind!=expected->kind ||
                !enp_read_uint(view.body, view.body_length, 16, 4, &query) ||
                query != expected->query) return false;
        }
    }
    answer->header = view.header;
    answer->length = view.body_length;
    answer->received_us = rx->received_us;
    memcpy(answer->body, view.body, view.body_length);
    return true;
}

/* Return only after consuming the MAC completion, even if ENP reply arrives
 * first. MAC_SUCCESS alone is never application success. No implicit retries. */
static bool exchange(const uint8_t *packet, size_t length,
                     const expectation_t *expected, answer_t *answer)
{
    if (!transport_ok) return false;
    const uint64_t start = now(), deadline = start + HC_HELLO_STAGE_US;
    const esp_err_t sent = hc_espnow_send(lamp_mac(), packet, length);
    if (sent == ESP_ERR_ESPNOW_NO_MEM) { (void)idle_until(deadline); return false; }
    if (sent != ESP_OK) {
        ESP_LOGE(TAG, "TX submission error=%d", (int)sent);
        transport_ok = false;
        return false;
    }
    bool done = false, matched = false;
    for (;;) {
        const esp_err_t status = hc_espnow_service();
        hc_espnow_completion_t completion;
        if (hc_espnow_take_completion(&completion)) {
            done = true;
            if (completion.outcome == HC_ESPNOW_MAC_SUCCESS) ++mac_success;
            else ++mac_fail;
        }
        if (status != ESP_OK) {
            ESP_LOGE(TAG, "Transport failed=%d", (int)status);
            transport_ok = false;
            return false;
        }
        hc_espnow_rx_t rx;
        for (unsigned i = 0; i < 8 && hc_espnow_receive(&rx); ++i) {
            if (consume_push(&rx)) continue;
            if (!matched && rx.received_us >= start && rx.received_us <= deadline)
                matched = match(expected, &rx, answer);
        }
        if (!transport_ok || !subscription_ok) return false;
        if (done && (matched || now() >= deadline)) return flush_heartbeat() && matched;
        /* SDK has its own TX deadline; this additional bound protects the
         * test owner even if the completion contract is violated. */
        if (now() >= deadline + HC_HELLO_STAGE_US) {
            transport_ok = false;
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static bool hello_stage(uint8_t body[HC_HELLO_BODY_SIZE],
                        const expectation_t *expected, answer_t *answer)
{
    const enp_header_t header = {
        .major = ENP_MAJOR, .minor = ENP_MINOR, .type = ENP_HELLO,
        .source_id = config.device_id, .destination_id = config.logical[0].id,
        .source_boot = session.boot_id, .destination_boot = expected->boot
    };
    uint8_t packet[ENP_STANDARD_MAX];
    size_t written;
    if (enp_auth_encode(&session.auth, config.logical[0].key, &header,
        body, HC_HELLO_BODY_SIZE, packet, sizeof(packet), &written) != ENP_OK) return false;
    for (unsigned i = 0; i < HC_HELLO_MAX_REPLIES && transport_ok; ++i)
        if (exchange(packet, written, expected, answer)) return true;
    return false;
}

static bool handshake(void)
{
    uint8_t body[HC_HELLO_BODY_SIZE] = {ENP_HELLO_INIT};
    if (!hc_enp_random_nonzero(body + 1, ENP_TOKEN_SIZE) ||
        !enp_write_uint(body, sizeof(body), 33, 2, ENP_STANDARD_MAX) ||
        !enp_write_uint(body, sizeof(body), 35, 2, ENP_STANDARD_MAX)) return false;
    answer_t answer;
    expectation_t expected = {.type=ENP_HELLO,.kind=ENP_HELLO_CHALLENGE,.tokens=body+1};
    const uint64_t start = now();
    if (!hello_stage(body, &expected, &answer)) return false;
    uint64_t tx, receive;
    if (!enp_read_uint(answer.body, answer.length, 33, 2, &tx) ||
        !enp_read_uint(answer.body, answer.length, 35, 2, &receive)) return false;
    memcpy(body + 17, answer.body + 17, ENP_TOKEN_SIZE);
    body[0] = ENP_HELLO_CONFIRM;
    expected.kind = ENP_HELLO_READY;
    expected.boot = answer.header.source_boot;
    expected.tx = (uint16_t)tx; expected.rx = (uint16_t)receive;
    if (!hello_stage(body, &expected, &answer)) return false;
    const uint32_t watermark = peer()->source_boot == expected.boot ? peer()->command_watermark : 0;
    *peer() = (hc_enp_peer_session_t){
        .established=true,.local_is_initiator=true,.source_boot=expected.boot,
        .last_exchange_us=answer.received_us,.tx_ceiling=expected.tx,.rx_ceiling=expected.rx,
        .command_watermark=watermark
    };
    memcpy(peer()->initiator, body+1, ENP_TOKEN_SIZE);
    memcpy(peer()->responder, body+17, ENP_TOKEN_SIZE);
    memcpy(summary, answer.body+HC_HELLO_BODY_SIZE, sizeof(summary));
    query_id = 0;
    ESP_LOGI(TAG, "HELLO READY authenticated ONLINE boot=%" PRIu64 " elapsed_us=%" PRIu64
             " catalogues=%u", expected.boot, answer.received_us-start, (unsigned)summary[0]);
    return true;
}

static bool connect(void)
{
    for (unsigned i = 0; i < 3 && transport_ok; ++i) {
        if (handshake()) return true;
        ESP_LOGW(TAG, "Handshake attempt %u failed", i+1);
        if (i < 2 && !idle_until(now()+HC_RECONNECT_INTERVAL_US)) break;
    }
    return false;
}

static bool read_query_status(uint8_t kind, const uint8_t *args, size_t length,
                              uint8_t want, answer_t *answer)
{
    uint8_t body[39] = {0}, packet[ENP_STANDARD_MAX];
    if (length > sizeof(body)-23 || query_id == UINT32_MAX) return false;
    const uint32_t query = ++query_id;
    body[20] = kind;
    if (!enp_write_uint(body, sizeof(body), 16, 4, query) ||
        !enp_write_uint(body, sizeof(body), 21, 2, length)) return false;
    if (length) memcpy(body+23, args, length);
    const expectation_t expected = {.type=ENP_RESPONSE,.kind=kind,.query=query};
    for (unsigned i = 0; i < HC_HELLO_MAX_REPLIES && transport_ok; ++i) {
        size_t written;
        if (hc_enp_session_encode(&session, &config, 0, now(), ENP_REQUEST,
            body, 23+length, packet, sizeof(packet), &written) != HC_ENP_RX_REPLY) return false;
        if (exchange(packet, written, &expected, answer)) {
            if (answer->body[21] == want) return true;
            ESP_LOGW(TAG, "READ kind=%u query=%" PRIu32 " status=%u",
                     (unsigned)kind, query, (unsigned)answer->body[21]);
            /* A contended owner copy is not a permanent failure. Retry
             * the same read query, with a fresh authenticated sequence. */
            if (answer->body[21] == ENP_RESPONSE_BUSY && i+1u < HC_HELLO_MAX_REPLIES) {
                if (!idle_until(now()+UINT64_C(20000))) return false;
                continue;
            }
            return false;
        }
    }
    ESP_LOGW(TAG, "READ kind=%u query=%" PRIu32 " no valid response", (unsigned)kind, query);
    return false;
}

static bool read_query(uint8_t kind,const uint8_t *args,size_t length,answer_t *answer)
{
    return read_query_status(kind,args,length,ENP_RESPONSE_OK,answer);
}

static bool wake_summary(void)
{
    answer_t answer;
    if (!read_query(ENP_GET_SUMMARY, NULL, 0, &answer) ||
        answer.length != 24+sizeof(summary) ||
        memcmp(answer.body+24, summary, sizeof(summary))) return false;
    hc_enp_session_note_exchange(peer(), answer.received_us);
    return true;
}

/* Streaming structural record validation and CRC, without a catalogue-sized
 * RAM cache. This verifies framing/count/content integrity, not UI decoding. */
typedef struct {
    uint32_t crc, count, remaining;
    uint8_t low;
    bool high_next;
} stream_check_t;
static bool stream_update(stream_check_t *s, const uint8_t *bytes, size_t length)
{
    for (size_t j=0; j<length; ++j) {
        const uint8_t b=bytes[j];
        s->crc ^= b;
        for (unsigned i=0; i<8; ++i)
            s->crc=(s->crc>>1)^((s->crc&1u)?UINT32_C(0xedb88320):0u);
        if (s->remaining) {
            if (--s->remaining == 0) ++s->count;
        } else if (!s->high_next) {
            s->low=b; s->high_next=true;
        } else {
            s->remaining=(uint32_t)s->low | (uint32_t)b<<8;
            s->high_next=false;
            if (!s->remaining) return false;
        }
    }
    return true;
}

static bool verify_catalogues(void)
{
    /* Approved current production configuration, not future hardware assumptions. */
    static const uint16_t expected_counts[]={1,13,12,19,19,18,281};
    const size_t ceiling=peer()->tx_ceiling < ENP_STANDARD_MAX ? peer()->tx_ceiling : ENP_STANDARD_MAX;
    if (ceiling <= 97) return false;
    const size_t max_chunk=ceiling-97;
    for (unsigned i=0; i<HC_CATALOGUE_COUNT; ++i) {
        const uint8_t *entry=summary+1+13*i;
        uint64_t count,size,crc;
        if (entry[0]!=i+1 ||
            !enp_read_uint(entry,13,3,2,&count) || count!=expected_counts[i] ||
            !enp_read_uint(entry,13,5,4,&size) || !size || size>ENP_CATALOGUE_MAX ||
            !enp_read_uint(entry,13,9,4,&crc)) {
            ESP_LOGE(TAG,"Catalogue %u unexpected descriptor/count",i+1);
            return false;
        }
        stream_check_t check={.crc=UINT32_MAX};
        for (uint32_t offset=0; offset<size;) {
            const size_t length=size-offset>max_chunk?max_chunk:(size_t)(size-offset);
            uint8_t args[13]={0};
            args[0]=entry[0];
            memcpy(args+1,entry+1,2);
            memcpy(args+3,entry+9,4);
            if (!enp_write_uint(args,sizeof(args),7,4,offset) ||
                !enp_write_uint(args,sizeof(args),11,2,length)) return false;
            answer_t answer;
            if (!read_query(ENP_GET_CHUNK,args,sizeof(args),&answer) ||
                answer.length!=37+length || memcmp(answer.body+24,args,13) ||
                !stream_update(&check,answer.body+37,length)) {
                ESP_LOGE(TAG,"Catalogue %u read failed at offset=%" PRIu32,i+1,offset);
                return false;
            }
            hc_enp_session_note_exchange(peer(),answer.received_us);
            offset+=(uint32_t)length;
        }
        const uint32_t actual=check.crc^UINT32_MAX;
        bool ok=!check.remaining&&!check.high_next&&check.count==count&&actual==crc;
        if (i==5) ok=ok&&size==676&&actual==UINT32_C(0x7e359753);
        if (i==6) ok=ok&&size==10450&&actual==UINT32_C(0x4398b631);
        ESP_LOGI(TAG,"Catalogue %u records=%" PRIu32 " bytes=%" PRIu64
                 " CRC32=%08" PRIX32 " %s",i+1,check.count,size,actual,ok?"PASS":"FAIL");
        if (!ok) return false;
    }
    return true;
}

static bool active_heartbeat(void)
{
    unsigned passed=0;
    bool reconnected=false;
    for (unsigned i=0; i<10 && transport_ok && passed<3; ++i) {
        const uint64_t start=now();
        if (hc_enp_session_availability(peer(),start)==HC_PEER_OFFLINE) {
            if (reconnected) return false;
            reconnected=true;
            if (!idle_until(start+HC_RECONNECT_INTERVAL_US) || !connect() || !wake_summary())
                return false;
            ESP_LOGI(TAG,"Active reconnect authenticated");
        }
        uint8_t packet[ENP_STANDARD_MAX];
        size_t written;
        if (hc_enp_session_probe(&session,&config,0,now(),true,
            packet,sizeof(packet),&written)==HC_ENP_RX_REPLY) {
            expectation_t expected={.type=ENP_HEARTBEAT,.query=peer()->probe_query};
            answer_t answer;
            if (exchange(packet,written,&expected,&answer)) {
                ++passed;
                ESP_LOGI(TAG,"Heartbeat %u authenticated RTT_us=%" PRIu64,
                    passed,answer.received_us-peer()->last_probe_us);
            } else ESP_LOGW(TAG,"Heartbeat no correlated reply");
        }
        if (passed<3 && !idle_until(now()+HC_HEARTBEAT_INTERVAL_US)) return false;
    }
    return passed==3;
}

/* Independent acceptance list from ENP_Metric_Register.csv, checked by
 * check_test_peer.py. No dynamic catalogue-sized cache, no product UI. */
typedef struct { uint16_t id; uint8_t type; } expected_metric_t;
static const expected_metric_t telemetry_expected[] = {
    {0x0701, ENP_VALUE_I64}, {0x0702, ENP_VALUE_I64}, {0x0703, ENP_VALUE_I16}, {0x0704, ENP_VALUE_U64},
    {0x0705, ENP_VALUE_U64}, {0x0706, ENP_VALUE_U64}, {0x0707, ENP_VALUE_U64}, {0x0708, ENP_VALUE_U64},
    {0x0709, ENP_VALUE_U64}, {0x070a, ENP_VALUE_U64}, {0x070b, ENP_VALUE_U64}, {0x070c, ENP_VALUE_U64},
    {0x070d, ENP_VALUE_U64}, {0x070e, ENP_VALUE_U64}, {0x070f, ENP_VALUE_U64}, {0x0710, ENP_VALUE_U64},
    {0x0711, ENP_VALUE_U64}, {0x0712, ENP_VALUE_U64},
};

static const expected_metric_t diagnostic_expected[] = {
    {0x0101, ENP_VALUE_U16}, {0x0102, ENP_VALUE_U16}, {0x0103, ENP_VALUE_U32}, {0x0104, ENP_VALUE_U32},
    {0x0105, ENP_VALUE_U32}, {0x0106, ENP_VALUE_U32}, {0x0107, ENP_VALUE_U32}, {0x0108, ENP_VALUE_U32},
    {0x0109, ENP_VALUE_U32}, {0x010a, ENP_VALUE_U32}, {0x010b, ENP_VALUE_U64}, {0x010c, ENP_VALUE_I32},
    {0x010d, ENP_VALUE_U64}, {0x010e, ENP_VALUE_U64}, {0x010f, ENP_VALUE_U64}, {0x0120, ENP_VALUE_U8},
    {0x0121, ENP_VALUE_U32}, {0x0122, ENP_VALUE_U32}, {0x0123, ENP_VALUE_U32}, {0x0124, ENP_VALUE_BOOL},
    {0x0125, ENP_VALUE_U8}, {0x0126, ENP_VALUE_U32}, {0x0127, ENP_VALUE_U32}, {0x0128, ENP_VALUE_U8},
    {0x0129, ENP_VALUE_U32}, {0x012a, ENP_VALUE_U32}, {0x012b, ENP_VALUE_U32}, {0x012c, ENP_VALUE_BOOL},
    {0x012d, ENP_VALUE_U8}, {0x012e, ENP_VALUE_U32}, {0x012f, ENP_VALUE_U32}, {0x0130, ENP_VALUE_U8},
    {0x0131, ENP_VALUE_U32}, {0x0132, ENP_VALUE_U32}, {0x0133, ENP_VALUE_U32}, {0x0134, ENP_VALUE_BOOL},
    {0x0135, ENP_VALUE_U8}, {0x0136, ENP_VALUE_U32}, {0x0137, ENP_VALUE_U32}, {0x0138, ENP_VALUE_U8},
    {0x0139, ENP_VALUE_U32}, {0x013a, ENP_VALUE_U32}, {0x013b, ENP_VALUE_U32}, {0x013c, ENP_VALUE_BOOL},
    {0x013d, ENP_VALUE_U8}, {0x013e, ENP_VALUE_U32}, {0x013f, ENP_VALUE_U32}, {0x0140, ENP_VALUE_U8},
    {0x0141, ENP_VALUE_U32}, {0x0142, ENP_VALUE_U32}, {0x0143, ENP_VALUE_U32}, {0x0144, ENP_VALUE_BOOL},
    {0x0145, ENP_VALUE_U8}, {0x0146, ENP_VALUE_U32}, {0x0147, ENP_VALUE_U32}, {0x0148, ENP_VALUE_U8},
    {0x0149, ENP_VALUE_U32}, {0x014a, ENP_VALUE_U32}, {0x014b, ENP_VALUE_U32}, {0x014c, ENP_VALUE_BOOL},
    {0x014d, ENP_VALUE_U8}, {0x014e, ENP_VALUE_U32}, {0x014f, ENP_VALUE_U32}, {0x0150, ENP_VALUE_U8},
    {0x0151, ENP_VALUE_U32}, {0x0152, ENP_VALUE_U32}, {0x0153, ENP_VALUE_U32}, {0x0154, ENP_VALUE_BOOL},
    {0x0155, ENP_VALUE_U8}, {0x0156, ENP_VALUE_U32}, {0x0157, ENP_VALUE_U32}, {0x0201, ENP_VALUE_U8},
    {0x0202, ENP_VALUE_U32}, {0x0204, ENP_VALUE_U64}, {0x0205, ENP_VALUE_U64}, {0x0206, ENP_VALUE_U64},
    {0x0207, ENP_VALUE_BOOL}, {0x0301, ENP_VALUE_U32}, {0x0302, ENP_VALUE_U32}, {0x0303, ENP_VALUE_U32},
    {0x0304, ENP_VALUE_U32}, {0x0305, ENP_VALUE_U32}, {0x0306, ENP_VALUE_U8}, {0x0307, ENP_VALUE_U16},
    {0x0308, ENP_VALUE_U8}, {0x0309, ENP_VALUE_U32}, {0x0321, ENP_VALUE_U32}, {0x0322, ENP_VALUE_U32},
    {0x0324, ENP_VALUE_U32}, {0x0325, ENP_VALUE_U32}, {0x0326, ENP_VALUE_U32}, {0x0327, ENP_VALUE_U32},
    {0x0328, ENP_VALUE_U32}, {0x0329, ENP_VALUE_U32}, {0x032a, ENP_VALUE_U32}, {0x032b, ENP_VALUE_U32},
    {0x032c, ENP_VALUE_U32}, {0x032d, ENP_VALUE_U32}, {0x0342, ENP_VALUE_U32}, {0x0344, ENP_VALUE_U32},
    {0x0345, ENP_VALUE_U32}, {0x0347, ENP_VALUE_U32}, {0x0348, ENP_VALUE_U32}, {0x0349, ENP_VALUE_U32},
    {0x034a, ENP_VALUE_U32}, {0x034b, ENP_VALUE_U32}, {0x034d, ENP_VALUE_U32}, {0x0401, ENP_VALUE_U8},
    {0x0402, ENP_VALUE_U8}, {0x0403, ENP_VALUE_U8}, {0x0404, ENP_VALUE_U8}, {0x0405, ENP_VALUE_U32},
    {0x0406, ENP_VALUE_U32}, {0x0407, ENP_VALUE_U64}, {0x0408, ENP_VALUE_BOOL}, {0x0501, ENP_VALUE_U16},
    {0x0502, ENP_VALUE_I32}, {0x0503, ENP_VALUE_U8}, {0x0504, ENP_VALUE_U64}, {0x0505, ENP_VALUE_U16},
    {0x0506, ENP_VALUE_I32}, {0x0507, ENP_VALUE_U8}, {0x0508, ENP_VALUE_U64}, {0x0509, ENP_VALUE_U64},
    {0x050a, ENP_VALUE_U64}, {0x050b, ENP_VALUE_U64}, {0x050c, ENP_VALUE_U64}, {0x0601, ENP_VALUE_U32},
    {0x0602, ENP_VALUE_U32}, {0x0603, ENP_VALUE_U64}, {0x0604, ENP_VALUE_U64}, {0x0605, ENP_VALUE_U64},
    {0x0606, ENP_VALUE_U64}, {0x0607, ENP_VALUE_U64}, {0x0608, ENP_VALUE_U64}, {0x0609, ENP_VALUE_U64},
    {0x060a, ENP_VALUE_U64}, {0x060b, ENP_VALUE_U64}, {0x060c, ENP_VALUE_U64}, {0x060d, ENP_VALUE_U64},
    {0x060e, ENP_VALUE_U64}, {0x060f, ENP_VALUE_U8}, {0x0610, ENP_VALUE_U64}, {0x0611, ENP_VALUE_U64},
    {0x0612, ENP_VALUE_U64}, {0x0613, ENP_VALUE_U64}, {0x0614, ENP_VALUE_U64}, {0x0615, ENP_VALUE_U64},
    {0x0616, ENP_VALUE_U8}, {0x0617, ENP_VALUE_U8}, {0x0618, ENP_VALUE_U8}, {0x0619, ENP_VALUE_U32},
    {0x061a, ENP_VALUE_U32}, {0x061b, ENP_VALUE_U32}, {0x061c, ENP_VALUE_U32}, {0x061d, ENP_VALUE_U32},
    {0x061e, ENP_VALUE_U64}, {0x061f, ENP_VALUE_U64}, {0x0620, ENP_VALUE_U64}, {0x0621, ENP_VALUE_U64},
    {0x0622, ENP_VALUE_U64}, {0x0720, ENP_VALUE_I32}, {0x0721, ENP_VALUE_I32}, {0x0722, ENP_VALUE_I32},
    {0x0723, ENP_VALUE_U16}, {0x0724, ENP_VALUE_U16}, {0x0725, ENP_VALUE_I32}, {0x0726, ENP_VALUE_I32},
    {0x0727, ENP_VALUE_U8}, {0x0728, ENP_VALUE_U8}, {0x0729, ENP_VALUE_U8}, {0x072a, ENP_VALUE_U8},
    {0x072b, ENP_VALUE_U8}, {0x072c, ENP_VALUE_U32}, {0x072d, ENP_VALUE_BOOL}, {0x072e, ENP_VALUE_BOOL},
    {0x0731, ENP_VALUE_I64}, {0x0732, ENP_VALUE_I16}, {0x0801, ENP_VALUE_BOOL}, {0x0802, ENP_VALUE_U32},
    {0x0803, ENP_VALUE_U8}, {0x0804, ENP_VALUE_U32}, {0x0805, ENP_VALUE_U32}, {0x0806, ENP_VALUE_BOOL},
    {0x0807, ENP_VALUE_U8}, {0x0808, ENP_VALUE_U8}, {0x0809, ENP_VALUE_U8}, {0x080a, ENP_VALUE_U32},
    {0x080b, ENP_VALUE_U32}, {0x080c, ENP_VALUE_U32}, {0x080d, ENP_VALUE_U32}, {0x080e, ENP_VALUE_U32},
    {0x080f, ENP_VALUE_U32}, {0x0810, ENP_VALUE_U64}, {0x0811, ENP_VALUE_U32}, {0x0901, ENP_VALUE_BOOL},
    {0x0902, ENP_VALUE_BOOL}, {0x0903, ENP_VALUE_BOOL}, {0x0904, ENP_VALUE_U8}, {0x0905, ENP_VALUE_U32},
    {0x0906, ENP_VALUE_U32}, {0x0907, ENP_VALUE_U32}, {0x0908, ENP_VALUE_U32}, {0x0909, ENP_VALUE_U32},
    {0x090a, ENP_VALUE_U32}, {0x090b, ENP_VALUE_U32}, {0x090c, ENP_VALUE_U32}, {0x090d, ENP_VALUE_U32},
    {0x090e, ENP_VALUE_U32}, {0x090f, ENP_VALUE_BOOL}, {0x0910, ENP_VALUE_I32}, {0x0911, ENP_VALUE_I32},
    {0x0912, ENP_VALUE_I32}, {0x0a01, ENP_VALUE_BOOL}, {0x0a02, ENP_VALUE_U8}, {0x0a03, ENP_VALUE_U8},
    {0x0a04, ENP_VALUE_U8}, {0x0a05, ENP_VALUE_U64}, {0x0a06, ENP_VALUE_U64}, {0x0a07, ENP_VALUE_U64},
    {0x0a08, ENP_VALUE_U64}, {0x0a09, ENP_VALUE_U64}, {0x0a0a, ENP_VALUE_U64}, {0x0a0b, ENP_VALUE_U64},
    {0x0a0c, ENP_VALUE_U64}, {0x0a0d, ENP_VALUE_U64}, {0x0a0e, ENP_VALUE_U64}, {0x0a0f, ENP_VALUE_U64},
    {0x0a10, ENP_VALUE_U8}, {0x0a11, ENP_VALUE_U8}, {0x0a12, ENP_VALUE_U8}, {0x0a13, ENP_VALUE_I32},
    {0x0a14, ENP_VALUE_U64}, {0x0a40, ENP_VALUE_U64}, {0x0a41, ENP_VALUE_I8}, {0x0a42, ENP_VALUE_U8},
    {0x0a43, ENP_VALUE_U64}, {0x0a44, ENP_VALUE_U64}, {0x0a45, ENP_VALUE_U64}, {0x0a46, ENP_VALUE_U64},
    {0x0a47, ENP_VALUE_U64}, {0x0a48, ENP_VALUE_I8}, {0x0a49, ENP_VALUE_U8}, {0x0a4a, ENP_VALUE_U64},
    {0x0a4b, ENP_VALUE_U64}, {0x0a4c, ENP_VALUE_U64}, {0x0a4d, ENP_VALUE_U64}, {0x0a4e, ENP_VALUE_U64},
    {0x0a4f, ENP_VALUE_I8}, {0x0a50, ENP_VALUE_U8}, {0x0a51, ENP_VALUE_U64}, {0x0a52, ENP_VALUE_U64},
    {0x0a53, ENP_VALUE_U64}, {0x0a54, ENP_VALUE_U64}, {0x0a55, ENP_VALUE_U64}, {0x0a56, ENP_VALUE_I8},
    {0x0a57, ENP_VALUE_U8}, {0x0a58, ENP_VALUE_U64}, {0x0a59, ENP_VALUE_U64}, {0x0a5a, ENP_VALUE_U64},
    {0x0a5b, ENP_VALUE_U64}, {0x0a5c, ENP_VALUE_U64}, {0x0a5d, ENP_VALUE_I8}, {0x0a5e, ENP_VALUE_U8},
    {0x0a5f, ENP_VALUE_U64}, {0x0a60, ENP_VALUE_U64}, {0x0a61, ENP_VALUE_U64}, {0x0a62, ENP_VALUE_U64},
    {0x0a63, ENP_VALUE_U64}, {0x0a64, ENP_VALUE_I8}, {0x0a65, ENP_VALUE_U8}, {0x0a66, ENP_VALUE_U64},
    {0x0a67, ENP_VALUE_U64}, {0x0a68, ENP_VALUE_U64}, {0x0a69, ENP_VALUE_U64}, {0x0b01, ENP_VALUE_U32},
    {0x0b02, ENP_VALUE_U32}, {0x0b03, ENP_VALUE_U32}, {0x0b04, ENP_VALUE_U32}, {0x0b05, ENP_VALUE_U32},
    {0x0b06, ENP_VALUE_U64},
};

static bool verify_state_and_safety(void)
{
    answer_t answer;
    bool got_state=false;
    for (unsigned attempt=0;attempt<3;++attempt) {
        if (!read_query(ENP_GET_STATE,NULL,0,&answer) ||
            answer.length!=24+ENP_STATE_SIZE) return false;
        const uint8_t *s=answer.body+24;
        uint64_t valid, revision, faults, generation, brightness, effect;
        if (!enp_read_uint(s,ENP_STATE_SIZE,20,2,&valid) ||
            !enp_read_uint(s,ENP_STATE_SIZE,8,4,&revision) ||
            !enp_read_uint(s,ENP_STATE_SIZE,31,4,&faults) ||
            !enp_read_uint(s,ENP_STATE_SIZE,35,4,&generation) ||
            !enp_read_uint(s,ENP_STATE_SIZE,47,2,&effect) ||
            !enp_read_uint(s,ENP_STATE_SIZE,55,1,&brightness)) return false;
        /* Authority is mandatory; isolated fresh boot must never be ACTIVE
         * or permit TX. Missing optional owner copies can be transient. */
        if (!(valid&16u) || s[26] || generation ||
            ((valid&1u) && (s[22]!=2 || s[23]!=0 || s[24]!=1 || s[25]!=2 || faults)) ||
            (valid&8u)) {
            ESP_LOGE(TAG,"GET_STATE unexpected authority/power/confirmed record");
            return false;
        }
        if ((valid&23u)==23u && revision && effect) {
            ESP_LOGI(TAG,"GET_STATE PASS validity=%04" PRIX64 " state=%u Gate=%u OE=%u TX=%u revision=%" PRIu64 " effect=%" PRIu64 " brightness=%" PRIu64,
                valid,(unsigned)s[22],(unsigned)s[24],(unsigned)s[25],(unsigned)s[26],
                revision,effect,brightness);
            hc_enp_session_note_exchange(peer(),answer.received_us);
            got_state=true; break;
        }
        if (!idle_until(now()+UINT64_C(20000))) return false;
    }
    if (!got_state) { ESP_LOGE(TAG,"GET_STATE missing required owner data"); return false; }

    bool got_safety=false;
    for (unsigned attempt=0;attempt<3;++attempt) {
        if (!read_query(ENP_GET_SAFETY,NULL,0,&answer) ||
            answer.length!=24+ENP_SAFETY_SIZE) return false;
        const uint8_t *s=answer.body+24;
        uint64_t valid, generation, incident, causes, blockers;
        if (!enp_read_uint(s,ENP_SAFETY_SIZE,32,2,&valid) ||
            !enp_read_uint(s,ENP_SAFETY_SIZE,20,4,&generation) ||
            !enp_read_uint(s,ENP_SAFETY_SIZE,24,8,&incident) ||
            !enp_read_uint(s,ENP_SAFETY_SIZE,36,4,&causes) ||
            !enp_read_uint(s,ENP_SAFETY_SIZE,40,4,&blockers)) return false;
        if (!(valid&1u) || s[34] || s[35] || s[44] || s[48] ||
            generation || incident || causes || (valid&4u)) {
            ESP_LOGE(TAG,"GET_SAFETY unexpected latch/authority/recovery");
            return false;
        }
        if (valid&2u) {
            ESP_LOGI(TAG,"GET_SAFETY PASS validity=%04" PRIX64 " latch=%u blockers=%08" PRIX64 " current=%u temperature=%u",
                valid,(unsigned)s[34],blockers,(unsigned)s[46],(unsigned)s[47]);
            hc_enp_session_note_exchange(peer(),answer.received_us);
            got_safety=true; break;
        }
        if (!idle_until(now()+UINT64_C(20000))) return false;
    }
    if (!got_safety) { ESP_LOGE(TAG,"GET_SAFETY missing coherent Safety owner data"); return false; }
    if (!read_query(ENP_GET_INCIDENT,NULL,0,&answer) ||
        answer.length!=24+ENP_INCIDENT_SIZE) return false;
    for (size_t i=24;i<answer.length;++i)
        if (answer.body[i]) { ESP_LOGE(TAG,"Unexpected incident after fresh isolated boot"); return false; }
    hc_enp_session_note_exchange(peer(),answer.received_us);
    ESP_LOGI(TAG,"GET_INCIDENT PASS: canonical absent record (no fault injection)");
    return true;
}

/* Require only known invariants of the present two-device isolated test.
 * Other sensor/energy/diagnostic values may be valid, invalid or N/A.
 * Missing values are not interpreted as zero. */
static bool metric_invariant(uint16_t id,uint8_t width,uint64_t raw)
{
    if (id==0x0708 || id==0x0709 || id==0x070c || id==0x070d || id==0x0710 ||
        id==0x0601 || id==0x0602 ||
        (id>=0x0a44 && id<=0x0a69)) return width==0;
    /* Before this run's first command the receipt service is valid and empty. */
    if (id==0x0a0e || id==0x0a0f) return width==8 && raw==0;
    if (id==0x0a10) return width==1 && raw==0;
    if (id>=0x0120 && id<=0x0157) {
        const unsigned f=(id-0x0120u)%8u;
        if (f==4) return width==1 && raw==1;  /* task operational */
        if (f==7) return width==4 && raw==0;  /* late intervals */
    }
    switch(id) {
    case 0x0403: return width==1 && raw==1; /* commanded Gate LOW */
    case 0x0404: return width==1 && raw==2; /* commanded OE HIGH */
    case 0x0408: case 0x0801: return width==1 && !raw;
    case 0x0802: case 0x0804: return width==4 && !raw;
    case 0x0609: case 0x0613: case 0x0614: case 0x0615:
        return width==8 && !raw;
    case 0x0616: return width==1 && raw==2;
    case 0x0a01: case 0x0a03: return width==1 && raw==1;
    case 0x0a02: return width==1 && raw==6;
    case 0x0a40: return width==8 && raw==config.device_id;
    case 0x0a43: return width==8 && !raw; /* responder does not initiate probes */
    default: return true;
    }
}

static void log_selected(uint16_t id,uint8_t type,uint16_t quality,
                         uint8_t width,uint64_t raw,const uint8_t *data)
{
    /* A small representative set for cross-check with lamp Monitor, not a
     * second UI or 299-line dump. Native units and quality are retained. */
    const bool selected=(id>=0x0701 && id<=0x0703) ||
        (id>=0x0101 && id<=0x0108) || id==0x0153 || id==0x0156 ||
        id==0x0720 || id==0x0722 || id==0x0727 ||
        id==0x0a05 || id==0x0a06 || id==0x0a07 || id==0x0a0a ||
        id==0x0a0b || id==0x0a0c || id==0x0a0d ||
        (id>=0x0a0e && id<=0x0a10) || id==0x0a13 ||
        id==0x0a14 || id==0x0a41 || id==0x0a43 || id==0x0a44;
    if (!selected) return;
    if (!width) {
        ESP_LOGI(TAG,"Metric %04x N/A quality=%04x",(unsigned)id,(unsigned)quality);
        return;
    }
    if (type==ENP_VALUE_I8 || type==ENP_VALUE_I16 ||
        type==ENP_VALUE_I32 || type==ENP_VALUE_I64) {
        int64_t signed_value;
        if (enp_read_int(data,width,0,width,&signed_value))
            ESP_LOGI(TAG,"Metric %04x value=%" PRId64 " quality=%04x",
                (unsigned)id,signed_value,(unsigned)quality);
    } else ESP_LOGI(TAG,"Metric %04x value=%" PRIu64 " quality=%04x",
                (unsigned)id,raw,(unsigned)quality);
}

static bool verify_metric_group(uint8_t kind,uint8_t group,const expected_metric_t *expected,
                                size_t count)
{
    uint16_t cursor=0;
    unsigned valid_count=0, absent_count=0, pages=0;
    if (!count || count>=UINT16_MAX) return false;
    do {
        uint8_t args[3]={group,0,0};
        if (!enp_write_uint(args,sizeof(args),1,2,cursor)) return false;
        answer_t answer;
        if (!read_query(kind,args,sizeof(args),&answer) ||
            answer.length<24u+23u) return false;
        const uint8_t *p=answer.body+24;
        const size_t size=answer.length-24u;
        uint64_t first,next,captured,serialized;
        const unsigned n=p[22];
        if (p[0]!=group || p[1] || !n ||
            !enp_read_uint(p,size,2,2,&first) || first!=cursor ||
            !enp_read_uint(p,size,4,2,&next) ||
            !enp_read_uint(p,size,6,8,&captured) ||
            !enp_read_uint(p,size,14,8,&serialized) || serialized<captured ||
            (size_t)cursor+n>count ||
            next!=((size_t)cursor+n==count?UINT16_MAX:(uint64_t)cursor+n))
            return false;
        size_t pos=23;
        for (unsigned j=0;j<n;++j) {
            if (pos>size || size-pos<21) return false;
            uint64_t id,q,sequence,timestamp,raw=0;
            const uint8_t width=p[pos+4];
            const expected_metric_t *want=&expected[cursor+j];
            if (width>size-pos-21 ||
                !enp_read_uint(p,size,pos,2,&id) || id!=want->id ||
                !enp_read_uint(p,size,pos+2,2,&q) ||
                !enp_read_uint(p,size,pos+5,8,&sequence) ||
                !enp_read_uint(p,size,pos+13,8,&timestamp) ||
                ((q&ENP_QUALITY_TIMESTAMP_VALID)?timestamp>serialized:timestamp!=0) ||
                (!(q&ENP_QUALITY_SEQUENCE_VALID) && sequence) ||
                !!(q&ENP_QUALITY_VALID)!=!!width ||
                !enp_metric_value_valid(want->type,p+pos+21,width) ||
                (width && !enp_read_uint(p,size,pos+21,width,&raw)) ||
                !metric_invariant((uint16_t)id,width,raw)) {
                ESP_LOGE(TAG,"Metric %04x validation FAIL",(unsigned)want->id);
                return false;
            }
            if (width) ++valid_count; else ++absent_count;
            log_selected((uint16_t)id,want->type,(uint16_t)q,width,raw,p+pos+21);
            pos+=21u+width;
        }
        if (pos!=size) return false;
        ++pages;
        hc_enp_session_note_exchange(peer(),answer.received_us);
        cursor=(uint16_t)next;
    } while (cursor!=UINT16_MAX);
    ESP_LOGI(TAG,"%s group=%u metrics=%u valid=%u N/A=%u pages=%u PASS",
        kind==ENP_GET_TELEMETRY?"TELEMETRY":"DIAGNOSTICS",(unsigned)group,
        (unsigned)count,valid_count,absent_count,pages);
    return valid_count+absent_count==count;
}

static bool verify_application_reads(void)
{
    if (!verify_state_and_safety() ||
        !verify_metric_group(ENP_GET_TELEMETRY,7,telemetry_expected,
                             sizeof(telemetry_expected)/sizeof(telemetry_expected[0])))
        return false;
    const size_t total=sizeof(diagnostic_expected)/sizeof(diagnostic_expected[0]);
    size_t index=0;
    for (unsigned group=1;group<=11;++group) {
        const size_t first=index;
        while(index<total && (diagnostic_expected[index].id>>8)==group) ++index;
        if (!verify_metric_group(ENP_GET_DIAGNOSTICS,(uint8_t)group,
                                  diagnostic_expected+first,index-first)) return false;
    }
    if (index!=total) return false;
    ESP_LOGI(TAG,"APPLICATION READ SERVICES PASS: State/Safety/Incident + 18/281 metrics");
    return true;
}

/* Read a bounded consecutive diagnostic slice; codec already verifies
 * whole sample framing. No new lamp API or execution ACK. */
typedef struct { uint8_t width; uint64_t raw; } observation_t;
static bool observe(uint8_t group,uint16_t cursor,uint16_t first_id,
                    observation_t *out,size_t count)
{
    size_t done=0;
    while (done<count) {
        uint8_t args[3]={group,0,0};
        answer_t answer;
        if (!enp_write_uint(args,3,1,2,cursor) ||
            !read_query(ENP_GET_DIAGNOSTICS,args,3,&answer) || answer.length<47)
            return false;
        const uint8_t *p=answer.body+24;
        const size_t n=answer.length-24;
        uint64_t first,next;
        if (p[0]!=group || p[1] || !p[22] ||
            !enp_read_uint(p,n,2,2,&first) || first!=cursor ||
            !enp_read_uint(p,n,4,2,&next)) return false;
        size_t pos=23;
        for (unsigned i=0;i<p[22];++i) {
            uint64_t id,q,raw=0;
            if (pos>n || n-pos<21) return false;
            const uint8_t width=p[pos+4];
            if (width>n-pos-21 || !enp_read_uint(p,n,pos,2,&id) ||
                !enp_read_uint(p,n,pos+2,2,&q) ||
                !!(q&ENP_QUALITY_VALID)!=!!width ||
                (width && !enp_read_uint(p,n,pos+21,width,&raw))) return false;
            if (done<count) {
                if (id!=(uint64_t)first_id+done) return false;
                out[done++]=(observation_t){.width=width,.raw=raw};
            }
            pos+=21u+width;
        }
        if (pos!=n) return false;
        hc_enp_session_note_exchange(peer(),answer.received_us);
        if (done<count) {
            if (next!=cursor+p[22] || next>=UINT16_MAX) return false;
            cursor=(uint16_t)next;
        }
    }
    return true;
}

/* Source 2 = ESP-NOW, internal completion results 5 UNSUPPORTED,
 * 6 NO_CHANGE, 9 INVALID_STATE (ENP Finalization section 11).
 * The latest completion is observed, not inferred from receipt ACCEPTED. */
static bool completed(uint32_t id,uint16_t op,uint8_t result,uint64_t accepted)
{
    for (unsigned i=0;i<5;++i) {
        observation_t v[7];
        if (!observe(3,2,0x0303,v,7) || v[0].width!=4 || v[0].raw!=accepted)
            return false;
        if (v[3].width==1 && v[4].width==2 && v[5].width==1 && v[6].width==4 &&
            v[6].raw==id) {
            if (v[3].raw!=2 || v[4].raw!=op || v[5].raw!=result) return false;
            ESP_LOGI(TAG,"CONTROL completion request=%" PRIu32 " op=%u result=%u accepted_total=%" PRIu64 " PASS",
                id,(unsigned)op,(unsigned)result,accepted);
            return true;
        }
        if (!idle_until(now()+UINT64_C(50000))) return false;
    }
    return false;
}

static bool command_receipt(uint32_t id,uint16_t op,uint64_t epoch,uint32_t generation,
                            const uint8_t *args,size_t length,uint8_t expected_receipt)
{
    /* Deliberately no automatic ON, toggle, recovery intent or actual OTA. */
    if (!id || length>8 || (length && !args) ||
        (op!=ENP_POWER_OFF && op!=ENP_SET_BRIGHTNESS && op!=ENP_OTA_START)) return false;
    uint8_t body[44]={0},packet[ENP_STANDARD_MAX];
    if (!enp_write_uint(body,sizeof(body),16,4,id) ||
        !enp_write_uint(body,sizeof(body),20,2,op) ||
        !enp_write_uint(body,sizeof(body),22,8,epoch) ||
        !enp_write_uint(body,sizeof(body),30,4,generation)) return false;
    body[34]=ENP_INTENT_AUTOMATION;
    body[35]=(uint8_t)length;
    if (length) memcpy(body+36,args,length);
    const expectation_t expected={.type=ENP_COMMAND_ACK,.kind=(uint8_t)op,.query=id};
    for (unsigned i=0;i<HC_HELLO_MAX_REPLIES && transport_ok;++i) {
        size_t written;
        answer_t answer;
        if (hc_enp_session_encode(&session,&config,0,now(),ENP_COMMAND,body,36+length,
            packet,sizeof(packet),&written)!=HC_ENP_RX_REPLY) return false;
        if (!exchange(packet,written,&expected,&answer)) continue;
        if (answer.length!=23) return false;
        ESP_LOGI(TAG,"COMMAND request=%" PRIu32 " op=%u receipt=%u expected=%u attempt=%u",
            id,(unsigned)op,(unsigned)answer.body[22],(unsigned)expected_receipt,i+1);
        if (answer.body[22]!=expected_receipt) return false;
        if (expected_receipt==ENP_RECEIPT_ACCEPTED)
            hc_enp_session_note_exchange(peer(),answer.received_us);
        return true;
    }
    ESP_LOGE(TAG,"COMMAND request=%" PRIu32 " outcome unknown; stop without new ID",id);
    return false;
}

static bool command_tests(void)
{
    answer_t answer;
    if (!read_query(ENP_GET_STATE,NULL,0,&answer) || answer.length!=24+ENP_STATE_SIZE)
        return false;
    uint8_t desired[17];
    const uint8_t *state=answer.body+24;
    uint64_t validity,epoch,generation;
    if (!enp_read_uint(state,ENP_STATE_SIZE,20,2,&validity) || (validity&23)!=23 ||
        (validity&8) || state[22]!=2 || state[23] || state[24]!=1 || state[25]!=2 || state[26] ||
        !enp_read_uint(state,ENP_STATE_SIZE,35,4,&generation) || generation ||
        !enp_read_uint(state,ENP_STATE_SIZE,39,8,&epoch) || epoch==UINT64_MAX)
        return false;
    memcpy(desired,state+47,sizeof(desired));
    observation_t baseline[7];
    if (!observe(3,2,0x0303,baseline,7) || baseline[0].width!=4 ||
        baseline[0].raw>UINT32_MAX-2u) return false;
    const uint64_t accepted=baseline[0].raw;
    const uint32_t gen=(uint32_t)generation;
    /* No command producer other than this fixture during the isolated run. */
    if (!command_receipt(1,ENP_POWER_OFF,epoch,gen,NULL,0,ENP_RECEIPT_ACCEPTED) ||
        !completed(1,ENP_POWER_OFF,6,accepted+1) ||
        !command_receipt(1,ENP_POWER_OFF,epoch,gen,NULL,0,ENP_RECEIPT_ACCEPTED) ||
        !command_receipt(1,ENP_POWER_OFF,epoch+1,gen,NULL,0,ENP_RECEIPT_REQUEST_ID_CONFLICT) ||
        !command_receipt(2,ENP_POWER_OFF,epoch+1,gen,NULL,0,ENP_RECEIPT_SAFETY_BLOCKED) ||
        !completed(1,ENP_POWER_OFF,6,accepted+1)) return false;
    const uint8_t brightness=42;
    if (!command_receipt(3,ENP_SET_BRIGHTNESS,epoch,gen,&brightness,1,ENP_RECEIPT_ACCEPTED) ||
        !completed(3,ENP_SET_BRIGHTNESS,9,accepted+2) ||
        !command_receipt(4,ENP_OTA_START,epoch,gen,NULL,0,ENP_RECEIPT_UNSUPPORTED) ||
        !completed(3,ENP_SET_BRIGHTNESS,9,accepted+2)) return false;

    /* Automated test identity must have no recovery permission. Test only
     * the denied permit request, never send a recovery POWER_ON. */
    uint8_t permit[16]={0};
    if (!enp_write_uint(permit,16,0,4,5) ||
        !enp_write_uint(permit,16,4,4,gen) ||
        !enp_write_uint(permit,16,8,8,epoch) ||
        !read_query_status(ENP_GET_PERMIT,permit,16,ENP_RESPONSE_UNAUTHORIZED,&answer) ||
        answer.length!=24) return false;
    ESP_LOGI(TAG,"GET_PERMIT unauthorized automated peer PASS");

    const uint64_t boot=peer()->source_boot;
    uint8_t old_token[16]; memcpy(old_token,peer()->responder,sizeof(old_token));
    if (!connect() || peer()->source_boot!=boot ||
        !memcmp(old_token,peer()->responder,sizeof(old_token)) ||
        !wake_summary() ||
        !command_receipt(3,ENP_SET_BRIGHTNESS,epoch,gen,&brightness,1,ENP_RECEIPT_ACCEPTED) ||
        !completed(3,ENP_SET_BRIGHTNESS,9,accepted+2)) return false;
    observation_t receipts[3];
    /* Wait one ordinary owner service interval, not a new command. */
    if (!idle_until(now()+UINT64_C(100000)) ||
        !observe(10,13,0x0a0e,receipts,3) ||
        receipts[0].width!=8 || receipts[0].raw<2 ||
        receipts[1].width!=8 || receipts[1].raw<2 ||
        receipts[2].width!=1 || receipts[2].raw!=4) return false;
    ESP_LOGI(TAG,"RECEIPTS duplicates=%" PRIu64 " retransmissions=%" PRIu64 " records=%" PRIu64 " PASS",
        receipts[0].raw,receipts[1].raw,receipts[2].raw);
    if (!read_query(ENP_GET_STATE,NULL,0,&answer) || answer.length!=24+ENP_STATE_SIZE ||
        memcmp(desired,answer.body+24+47,sizeof(desired)) ||
        !verify_state_and_safety()) return false;
    ESP_LOGI(TAG,"COMMAND SERVICES PASS: isolated STANDBY; no ON, no latch clear, no settings mutation");
    return true;
}

/* Independently check every pushed page's ordered ID/type/quality and
 * cursor. A new cursor-zero page supersedes an unfinished earlier cycle.
 * No 299-metric cache or duplicate application implementation. */
static bool validate_push_page(uint8_t type,const uint8_t *p,size_t size)
{
    if (size<23 || p[1] || !p[22]) return false;
    const bool telemetry=type==ENP_TELEMETRY;
    const unsigned group=p[0],n=p[22];
    const expected_metric_t *expected;
    size_t count;
    uint16_t *cursor;
    if (telemetry) {
        if (group!=7 || !(allowed_mask&HC_SUB_TELEMETRY)) return false;
        expected=telemetry_expected;
        count=sizeof(telemetry_expected)/sizeof(telemetry_expected[0]);
        cursor=&telemetry_next;
    } else {
        if (!group || group>11 || !(allowed_mask&(1u<<(group-1u)))) return false;
        const size_t total=sizeof(diagnostic_expected)/sizeof(diagnostic_expected[0]);
        size_t first=0,end;
        while (first<total && (diagnostic_expected[first].id>>8)<group) ++first;
        end=first;
        while (end<total && (diagnostic_expected[end].id>>8)==group) ++end;
        expected=diagnostic_expected+first; count=end-first;
        cursor=&diag_next[group-1u];
    }
    uint64_t first,next,captured,serialized;
    if (!enp_read_uint(p,size,2,2,&first) || (first && first!=*cursor) ||
        !enp_read_uint(p,size,4,2,&next) || first+n>count ||
        next!=(first+n==count?UINT16_MAX:first+n) ||
        !enp_read_uint(p,size,6,8,&captured) ||
        !enp_read_uint(p,size,14,8,&serialized) || serialized<captured) return false;
    size_t pos=23;
    for (unsigned i=0;i<n;++i) {
        uint64_t id,q,seq,stamp;
        if (pos>size || size-pos<21) return false;
        const uint8_t width=p[pos+4];
        const expected_metric_t *want=&expected[first+i];
        if (width>size-pos-21 || !enp_read_uint(p,size,pos,2,&id) || id!=want->id ||
            !enp_read_uint(p,size,pos+2,2,&q) || !!(q&ENP_QUALITY_VALID)!=!!width ||
            !enp_read_uint(p,size,pos+5,8,&seq) ||
            !enp_read_uint(p,size,pos+13,8,&stamp) ||
            ((q&ENP_QUALITY_TIMESTAMP_VALID)?stamp>serialized:stamp!=0) ||
            (!(q&ENP_QUALITY_SEQUENCE_VALID) && seq) ||
            !enp_metric_value_valid(want->type,p+pos+21,width)) return false;
        pos+=21u+width;
    }
    if (pos!=size) return false;
    *cursor=(uint16_t)next;
    ++metric_pages;
    if (next==UINT16_MAX) {
        if (telemetry) {
            ++telemetry_cycles;
            ESP_LOGI(TAG,"PUSH TELEMETRY cycle=%u coverage=%u PASS",telemetry_cycles,(unsigned)count);
        } else {
            diag_complete|=(uint16_t)(1u<<(group-1u));
            ESP_LOGI(TAG,"PUSH DIAGNOSTICS group=%u coverage=%u PASS",group,(unsigned)count);
        }
    }
    return true;
}

static bool subscription_exchange(uint32_t query,uint8_t op,uint16_t mask,
    uint32_t lease,uint8_t want,answer_t *answer)
{
    uint8_t body[31]={0},packet[ENP_STANDARD_MAX];
    body[20]=op;
    if (!enp_write_uint(body,sizeof(body),16,4,query) ||
        !enp_write_uint(body,sizeof(body),21,2,mask) ||
        !enp_write_uint(body,sizeof(body),23,4,mask?HC_SUB_PERIOD_MS:0) ||
        !enp_write_uint(body,sizeof(body),27,4,lease)) return false;
    const expectation_t expected={.type=ENP_RESPONSE,.kind=ENP_SUBSCRIPTION_RESULT,.query=query};
    for (unsigned i=0;i<HC_HELLO_MAX_REPLIES && transport_ok && subscription_ok;++i) {
        size_t written;
        if (hc_enp_session_encode(&session,&config,0,now(),ENP_SUBSCRIPTION,body,sizeof(body),
            packet,sizeof(packet),&written)!=HC_ENP_RX_REPLY) return false;
        if (!exchange(packet,written,&expected,answer)) continue;
        ESP_LOGI(TAG,"SUBSCRIPTION query=%" PRIu32 " op=%u status=%u expected=%u",
            query,(unsigned)op,(unsigned)answer->body[21],(unsigned)want);
        return answer->body[21]==want && (want==ENP_RESPONSE_OK?answer->length==34:answer->length==24);
    }
    return false;
}
static bool subscription_values(const answer_t *answer,uint16_t mask,uint32_t maximum,uint64_t *remaining)
{
    uint64_t m,period;
    return answer->length==34 && enp_read_uint(answer->body,34,24,2,&m) && m==mask &&
        enp_read_uint(answer->body,34,26,4,&period) && period==(mask?HC_SUB_PERIOD_MS:0) &&
        enp_read_uint(answer->body,34,30,4,remaining) &&
        (mask?*remaining>0 && *remaining<=maximum:*remaining==0);
}
static bool subscription_read(uint16_t mask,uint32_t maximum,uint64_t *remaining)
{
    answer_t answer;
    return read_query(ENP_GET_SUBSCRIPTIONS,NULL,0,&answer) &&
        subscription_values(&answer,mask,maximum,remaining);
}
static bool quiet_window(void)
{
    /* Drain an already submitted packet before checking absence of traffic
     * for longer than the active heartbeat period. */
    if (!idle_until(now()+UINT64_C(300000))) return false;
    allowed_mask=0; quiet_push=true;
    uint64_t remaining;
    const bool ok=subscription_read(0,0,&remaining) &&
        idle_until(now()+HC_HEARTBEAT_INTERVAL_US+UINT64_C(300000));
    quiet_push=false;
    return ok;
}

static bool subscription_tests(void)
{
    answer_t answer;
    uint64_t remaining,initial,duplicate;
    observe_push=true;
    allowed_mask=0;
    quiet_push=true;
    if (!subscription_read(0,0,&remaining) || !wake_summary() ||
        !idle_until(now()+HC_HEARTBEAT_INTERVAL_US+UINT64_C(300000))) return false;
    quiet_push=false;
    ESP_LOGI(TAG,"PASSIVE session no unsolicited push PASS");

    allowed_mask=HC_SUB_MASK;
    const uint32_t replace=++query_id;
    const uint64_t start=now();
    if (!subscription_exchange(replace,ENP_SUBSCRIPTION_REPLACE,allowed_mask,12000,ENP_RESPONSE_OK,&answer) ||
        !subscription_values(&answer,allowed_mask,12000,&initial) ||
        !idle_until(now()+UINT64_C(1100000)) ||
        !subscription_exchange(replace,ENP_SUBSCRIPTION_REPLACE,allowed_mask,12000,ENP_RESPONSE_OK,&answer) ||
        !subscription_values(&answer,allowed_mask,12000,&duplicate) ||
        duplicate>=initial || initial-duplicate<900 ||
        !subscription_exchange(replace,ENP_SUBSCRIPTION_REPLACE,allowed_mask,11000,ENP_RESPONSE_INVALID_ARGUMENT,&answer) ||
        !subscription_exchange(replace-1,ENP_SUBSCRIPTION_REPLACE,allowed_mask,12000,ENP_RESPONSE_STALE,&answer))
        return false;
    ESP_LOGI(TAG,"LEASE exact duplicate no extension, conflict and stale mutation PASS");
    if (!idle_until(start+UINT64_C(7000000)) || !telemetry_cycles ||
        diag_complete!=0x07ffu || !state_updates || !safety_updates || !heartbeat_probes ||
        !subscription_read(allowed_mask,12000,&remaining) || remaining>=6000) return false;
    ESP_LOGI(TAG,"PUSH full coverage state=%u safety=%u probes=%u pages=%u diagnostic_mask=%04x PASS",
        state_updates,safety_updates,heartbeat_probes,metric_pages,(unsigned)diag_complete);
    const unsigned first_cycles=telemetry_cycles;
    if (!subscription_exchange(++query_id,ENP_SUBSCRIPTION_RENEW,allowed_mask,6000,ENP_RESPONSE_OK,&answer) ||
        !subscription_values(&answer,allowed_mask,6000,&remaining) || remaining<5000) return false;
    const uint64_t expires=answer.received_us+remaining*1000u;
    if (!idle_until(expires+UINT64_C(100000)) || telemetry_cycles<=first_cycles ||
        !quiet_window()) return false;
    const uint32_t stale=++query_id;
    if (!subscription_exchange(stale,ENP_SUBSCRIPTION_RENEW,HC_SUB_MASK,6000,ENP_RESPONSE_STALE,&answer) ||
        !subscription_exchange(stale,ENP_SUBSCRIPTION_RENEW,HC_SUB_MASK,6000,ENP_RESPONSE_STALE,&answer))
        return false;
    ESP_LOGI(TAG,"LEASE renewal, second cycle, expiry and no automatic renewal PASS");

    allowed_mask=HC_SUB_STATE;
    const unsigned before=state_updates;
    if (!subscription_exchange(++query_id,ENP_SUBSCRIPTION_REPLACE,allowed_mask,6000,ENP_RESPONSE_OK,&answer) ||
        !subscription_values(&answer,allowed_mask,6000,&remaining) ||
        !idle_until(now()+UINT64_C(400000)) || state_updates<=before ||
        !subscription_exchange(++query_id,ENP_SUBSCRIPTION_CLEAR,0,0,ENP_RESPONSE_OK,&answer) ||
        !subscription_values(&answer,0,0,&remaining) || !quiet_window()) return false;
    ESP_LOGI(TAG,"SUBSCRIPTION CLEAR and no unsolicited traffic PASS");

    allowed_mask=HC_SUB_STATE;
    const uint64_t boot=peer()->source_boot;
    uint8_t token[ENP_TOKEN_SIZE]; memcpy(token,peer()->responder,sizeof(token));
    if (!subscription_exchange(++query_id,ENP_SUBSCRIPTION_REPLACE,allowed_mask,6000,ENP_RESPONSE_OK,&answer) ||
        !subscription_values(&answer,allowed_mask,6000,&remaining) ||
        !connect() || peer()->source_boot!=boot || !memcmp(token,peer()->responder,sizeof(token)) ||
        !wake_summary() || !quiet_window() || !verify_state_and_safety()) return false;
    ESP_LOGI(TAG,"SUBSCRIPTION reconnect invalidation PASS; no automatic ON or replay");
    return subscription_ok && transport_ok;
}

static bool run(void)
{
    if (!connect() || !wake_summary() || !verify_catalogues() || !active_heartbeat()) return false;
    uint8_t before[HC_CATALOGUE_SUMMARY_SIZE];
    memcpy(before,summary,sizeof(before));
    const uint64_t boot=peer()->source_boot;
    uint8_t token[ENP_TOKEN_SIZE]; memcpy(token,peer()->responder,sizeof(token));
    const uint32_t before_sequence=peer()->tx_sequence;
    /* Normal sleeping remote: silence, retained-session summary, no full
     * re-download or power action. No deliberately induced RF failure. */
    if (!idle_until(now()+HC_PEER_OFFLINE_US+UINT64_C(1000000))) return false;
    const bool retained=hc_enp_session_current(peer(),now()) &&
        hc_enp_session_availability(peer(),now())==HC_PEER_OFFLINE;
    if (!retained || !wake_summary() || peer()->source_boot!=boot ||
        memcmp(token,peer()->responder,sizeof(token)) ||
        peer()->tx_sequence<=before_sequence) {
        ESP_LOGE(TAG,"Retained-session wake FAIL");
        return false;
    }
    ESP_LOGI(TAG,"Passive wake PASS: OFFLINE -> ONLINE, same session and summary");
    /* Explicit normal same-boot reconnect, not a radio-loss injection. */
    if (!connect() || peer()->source_boot!=boot ||
        !memcmp(token,peer()->responder,sizeof(token)) ||
        peer()->tx_sequence!=0 || peer()->rx_sequence!=0 ||
        memcmp(before,summary,sizeof(before)) || !wake_summary()) {
        ESP_LOGE(TAG,"Fresh-session reconnect FAIL");
        return false;
    }
    ESP_LOGI(TAG,"Reconnect PASS: new tokens, same boot, summary unchanged");
    return verify_application_reads() && command_tests() && subscription_tests();
}

void app_main(void)
{
    uint8_t mac[6];
    if (hc_provisioning_read_mac(mac)==ESP_OK)
        ESP_LOGI(TAG,"STA MAC=%02x:%02x:%02x:%02x:%02x:%02x",
                 mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    const esp_err_t loaded=hc_provisioning_load(&config);
    if (loaded!=ESP_OK || config.device_type!=2 || config.role!=HC_ROLE_CONTROLLER ||
        config.physical_count!=1 || config.logical_count!=1 ||
        config.logical[0].role!=HC_ROLE_EXECUTOR ||
        !(config.logical[0].permissions&HC_PERMISSION_READ)) {
        ESP_LOGE(TAG,"Need valid controller with one READ-authorized executor; status=%d",(int)loaded);
        hc_provisioning_clear(&config);
        return;
    }
    const esp_err_t started=hc_espnow_start(config.pmk,config.physical,config.physical_count);
    hc_provisioning_clear_radio_keys(&config);
    hc_espnow_diagnostics_t radio;
    if (started!=ESP_OK) {
        ESP_LOGE(TAG,"Radio init failed=%d",(int)started);
        hc_provisioning_clear(&config);
        if (!hc_espnow_get_diagnostics(&radio)||!radio.cleanup_complete) retain_owner();
        return;
    }
    transport_ok=hc_espnow_get_diagnostics(&radio)&&!memcmp(radio.mac,config.mac,6)&&
        hc_enp_session_init(&session);
    const bool passed=transport_ok&&run();
    ESP_LOGI(TAG,"SESSION/CATALOGUE/READ/COMMAND/SUBSCRIPTION TEST %s; MACsuccess=%" PRIu32 " MACfail=%" PRIu32
             " transport_ok=%d; isolated STANDBY only",passed?"PASS":"FAIL",mac_success,mac_fail,transport_ok);
    hc_enp_session_deinit(&session);
    hc_provisioning_clear(&config);
    for (unsigned i=0;i<5;++i) {
        const esp_err_t err=hc_espnow_stop();
        if (err==ESP_OK) return;
        if (err!=ESP_ERR_INVALID_STATE) break;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGE(TAG,"Cleanup not confirmed; retaining transport owner until reset");
    retain_owner();
}
