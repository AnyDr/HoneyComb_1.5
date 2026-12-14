/* Verification-only ENP initiator. One owner, one outstanding transaction,
 * no command, subscription, recovery, UI or product firmware. */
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

static bool idle_until(uint64_t deadline)
{
    while (transport_ok && now() < deadline) {
        if (hc_espnow_service() != ESP_OK) { transport_ok = false; break; }
        hc_espnow_rx_t rx;
        for (unsigned i = 0; i < 8 && hc_espnow_receive(&rx); ++i) {}
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return transport_ok;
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
        /* Only the expected ordinary message type can enter this disposable
         * initiator's shared session gate. It never acts as a responder. */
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
            if (view.body[20] != expected->kind ||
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
        for (unsigned i = 0; i < 8 && hc_espnow_receive(&rx); ++i)
            if (!matched && rx.received_us >= start && rx.received_us <= deadline)
                matched = match(expected, &rx, answer);
        if (!transport_ok) return false;
        if (done && (matched || now() >= deadline)) return matched;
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

static bool read_query(uint8_t kind, const uint8_t *args, size_t length, answer_t *answer)
{
    uint8_t body[36] = {0}, packet[ENP_STANDARD_MAX];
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
            if (answer->body[21] == ENP_RESPONSE_OK) return true;
            ESP_LOGW(TAG, "READ kind=%u query=%" PRIu32 " status=%u",
                     (unsigned)kind, query, (unsigned)answer->body[21]);
            return false;
        }
    }
    ESP_LOGW(TAG, "READ kind=%u query=%" PRIu32 " no valid response", (unsigned)kind, query);
    return false;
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
    return true;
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
    ESP_LOGI(TAG,"SESSION/CATALOGUE TEST %s; MACsuccess=%" PRIu32 " MACfail=%" PRIu32
             " transport_ok=%d; no commands",passed?"PASS":"FAIL",mac_success,mac_fail,transport_ok);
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
