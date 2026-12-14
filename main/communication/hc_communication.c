#include "hc_communication.h"
#include "hc_provisioning.h"
#include "hc_enp_session.h"
#include "hc_enp_read.h"
#include "hc_enp_command.h"
#include "hc_enp_push.h"
#include <inttypes.h>
#include "communication_config.h"

#include <string.h>
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hc_bootstrap.h"
#include "hc_task_entries.h"
#include "hc_tasks.h"

#define HC_TX_REPLY_MAX_AGE_US HC_HELLO_STAGE_US
typedef struct {
    uint64_t queued_us;
    uint16_t length;
    uint8_t destination[HC_ESPNOW_MAC_SIZE],priority,peer_index;
    bool draft;
    uint8_t data[ENP_STANDARD_MAX];
} hc_comm_tx_t;

static TaskHandle_t s_owner;
static bool s_radio_attempted, s_tx_pending, s_cleanup_needed;
static unsigned s_cleanup_attempts;
static hc_comm_tx_t s_tx[HC_ESPNOW_TX_DEPTH];
static unsigned s_count;
static uint8_t s_tx_rr[HC_TX_CLASS_COUNT];
static hc_communication_metrics_t s_metrics;
static hc_provisioning_t s_provisioning;
static hc_enp_session_t s_session;
static hc_enp_receipts_t s_receipts;
static hc_catalogue_t s_catalogue;

static bool prepare_catalogue(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    if (!app) return false;
    /* Prefix of actual ELF SHA-256 fits the 48-byte metadata field. */
    static const char digits[] = "0123456789abcdef";
    char build_id[33];
    for (unsigned i = 0; i < 16; ++i) {
        build_id[2u*i] = digits[app->app_elf_sha256[i] >> 4];
        build_id[2u*i+1u] = digits[app->app_elf_sha256[i] & 15u];
    }
    build_id[32] = 0;
    hc_catalogue_identity_t identity = {
        .device_id = s_provisioning.device_id, .device_type = s_provisioning.device_type,
        .name = s_provisioning.name, .hardware_revision = "",
        .firmware_version = app->version, .mcu = "ESP32", .build_id = build_id
    };
    memcpy(identity.mac, s_provisioning.mac, sizeof(identity.mac));
    return hc_catalogue_init(&s_catalogue, &identity);
}

static void inc(uint64_t *value)
{
    if (*value != UINT64_MAX) ++*value;
}

static bool owner(void)
{
    hc_task_registry_entry_t entry;
    return s_owner && xTaskGetCurrentTaskHandle() == s_owner &&
        hc_tasks_get_entry(HC_TASK_COMMUNICATION, &entry) &&
        entry.handle == s_owner && entry.operational &&
        entry.startup_status == HC_STARTUP_OPERATIONAL;
}

/* The owner prepares radio/session resources before the terminal startup gate.
 * Service and enqueue remain prohibited until operational RELEASE. */
bool hc_communication_init(const uint8_t pmk[HC_ESPNOW_RADIO_KEY_SIZE],
                           const hc_espnow_peer_t *peers, size_t count)
{
    hc_task_registry_entry_t entry;
    TaskHandle_t current = xTaskGetCurrentTaskHandle();
    if (s_owner || !current || !hc_tasks_get_entry(HC_TASK_COMMUNICATION, &entry) ||
        entry.handle != current || !entry.creation_succeeded || entry.operational ||
        entry.startup_status != HC_STARTUP_ACKNOWLEDGED) return false;
    s_owner = current;
    s_metrics.rx_capacity = HC_ESPNOW_RX_DEPTH;
    s_metrics.tx_capacity = HC_ESPNOW_TX_DEPTH;
    s_metrics.status = HC_SUBSYSTEM_NOT_INITIALIZED;
    if (pmk || peers || count) {
        s_radio_attempted = true;
        const esp_err_t err = hc_espnow_start(pmk, peers, count);
        s_metrics.last_error = err;
        s_metrics.status = err == ESP_OK ? HC_SUBSYSTEM_READY : HC_SUBSYSTEM_FAILED;
        /* On start failure the transport already attempted cleanup. */
    }
    return true;
}

static bool unicast(const uint8_t *mac)
{
    uint8_t bits = 0;
    if (!mac || (mac[0] & 1U)) return false;
    for (unsigned i = 0; i < HC_ESPNOW_MAC_SIZE; ++i) bits |= mac[i];
    return bits != 0;
}

static void remove_tx(unsigned index)
{
    --s_count;
    if (index<s_count) memmove(s_tx+index,s_tx+index+1,(s_count-index)*sizeof(s_tx[0]));
}

/* Eight shared slots. Higher priority may replace the newest lowest-class
 * entry; accepted commands/incident remain in their owners. Equal priority
 * is FIFO within peer, rotating across logical peers. */
static esp_err_t queue_tx(const uint8_t *destination,const uint8_t *packet,size_t length,
    hc_tx_priority_t priority,unsigned peer_index,bool draft,uint64_t now)
{
    if (!owner() || s_metrics.status!=HC_SUBSYSTEM_READY) return ESP_ERR_INVALID_STATE;
    if (!unicast(destination) || !packet || !length || length>ENP_STANDARD_MAX ||
        priority>=HC_TX_CLASS_COUNT || peer_index>HC_PROVISION_MAX_PEERS)
        return ESP_ERR_INVALID_ARG;
    if (s_count==HC_ESPNOW_TX_DEPTH) {
        unsigned victim=0;
        for (unsigned i=1;i<s_count;++i)
            if (s_tx[i].priority>=s_tx[victim].priority) victim=i;
        inc(&s_metrics.tx_queue_drops);
        if (s_tx[victim].priority<=priority) return ESP_ERR_NO_MEM;
        remove_tx(victim);
        inc(&s_metrics.tx_discarded);
    }
    hc_comm_tx_t *slot=&s_tx[s_count++];
    slot->length=(uint16_t)length; slot->queued_us=now;
    slot->priority=(uint8_t)priority; slot->peer_index=(uint8_t)peer_index;
    slot->draft=draft;
    memcpy(slot->destination,destination,sizeof(slot->destination));
    memcpy(slot->data,packet,length);
    if (s_count>s_metrics.tx_high_water) s_metrics.tx_high_water=(uint8_t)s_count;
    return ESP_OK;
}

esp_err_t hc_communication_enqueue(const uint8_t destination[HC_ESPNOW_MAC_SIZE],
                                    const uint8_t *packet,size_t length)
{
    /* Opaque prepared packet; ENP application producers use queue_reply. */
    return queue_tx(destination,packet,length,HC_TX_RAW,HC_PROVISION_MAX_PEERS,false,0);
}

static hc_tx_priority_t reply_priority(const enp_packet_view_t *view)
{
    if (view->header.type==ENP_COMMAND_ACK) return HC_TX_RECEIPT;
    if (view->header.type==ENP_HEARTBEAT) return HC_TX_STATE;
    if (view->header.type==ENP_RESPONSE && view->body_length>=24) {
        switch (view->body[20]) {
        case ENP_GET_SAFETY: case ENP_GET_INCIDENT: return HC_TX_SAFETY;
        case ENP_GET_STATE: return HC_TX_STATE;
        case ENP_GET_TELEMETRY: return HC_TX_TELEMETRY;
        case ENP_GET_DIAGNOSTICS: return HC_TX_DIAGNOSTICS;
        case ENP_GET_SUMMARY: case ENP_GET_CHUNK: return HC_TX_CATALOGUE;
        default: break;
        }
    }
    return HC_TX_PROTOCOL;
}

static esp_err_t queue_reply(const uint8_t *destination,const uint8_t *packet,size_t length,uint64_t now)
{
    enp_packet_view_t view;
    if (enp_codec_peek(packet,length,&view)!=ENP_OK) return ESP_ERR_INVALID_ARG;
    for (unsigned i=0;i<s_provisioning.logical_count;++i)
        if (s_provisioning.logical[i].id==view.header.destination_id &&
            !memcmp(destination,s_provisioning.physical[s_provisioning.logical[i].physical_index].mac,
                    HC_ESPNOW_MAC_SIZE))
            return queue_tx(destination,packet,length,reply_priority(&view),i,
                view.header.type!=ENP_HELLO,now);
    return ESP_ERR_INVALID_ARG;
}

static unsigned select_tx(void)
{
    unsigned best=0,best_distance=0;
    for (unsigned i=0;i<s_count;++i) {
        const unsigned p=s_tx[i].priority;
        const unsigned distance=(s_tx[i].peer_index+HC_PROVISION_MAX_PEERS+1u-s_tx_rr[p])%
            (HC_PROVISION_MAX_PEERS+1u);
        if (!i || p<s_tx[best].priority || (p==s_tx[best].priority && distance<best_distance)) {
            best=i; best_distance=distance;
        }
    }
    return best;
}

static void collect_session_counters(void)
{
    if (!s_session.auth.ready) return;
    s_metrics.session_diagnostics_valid = true;
    s_metrics.enp_invalid = s_session.metrics.invalid;
    s_metrics.enp_unauthorized = s_session.metrics.unauthorized;
    s_metrics.enp_auth_failed = s_session.metrics.auth_failed;
    s_metrics.enp_replay = s_session.metrics.replay;
    s_metrics.receipt_diagnostics_valid = true;
    s_metrics.duplicate_requests = s_receipts.duplicates;
    s_metrics.receipt_retransmissions = s_receipts.retransmissions;
}

static void fail_transport(esp_err_t error)
{
    s_metrics.status = HC_SUBSYSTEM_FAILED;
    if (error != ESP_OK) s_metrics.last_error = error;
    while (s_count) {
        inc(&s_metrics.tx_discarded);
        --s_count;
    }
    s_tx_pending = false;
    s_cleanup_needed = true;
    collect_session_counters();
    hc_enp_session_deinit(&s_session);
    memset(&s_catalogue, 0, sizeof(s_catalogue));
    hc_provisioning_clear(&s_provisioning);
}

static bool collect_transport(void)
{
    hc_espnow_diagnostics_t d;
    s_metrics.transport_valid = false;
    s_metrics.radio_config_valid = false;
    s_metrics.init_heap_valid = false;
    s_metrics.rx_time_valid = s_metrics.tx_time_valid = s_metrics.tx_latency_valid = false;
    if (!s_radio_attempted || !hc_espnow_get_diagnostics(&d)) return false;
    s_metrics.transport_valid = true;
    s_metrics.radio_config_valid = d.radio_config_valid;
    s_metrics.init_heap_valid = d.init_heap_valid;
    s_metrics.rx_time_valid = d.rx_time_valid;
    s_metrics.tx_time_valid = d.tx_time_valid;
    s_metrics.tx_latency_valid = d.tx_latency_valid;
    s_metrics.tx_locked = d.tx_locked;
    s_metrics.tx_in_flight = d.tx_in_flight;
    s_metrics.cleanup_complete = d.cleanup_complete;
    s_metrics.power_save_disabled = d.power_save_disabled;
    s_metrics.radio_state = (uint8_t)d.state;
    s_metrics.failed_stage = (uint8_t)d.failed_stage;
    s_metrics.channel = d.channel;
    s_metrics.bandwidth_mhz = d.bandwidth_mhz;
    s_metrics.encrypted_peers = d.encrypted_peers;
    s_metrics.rx_occupancy = d.rx_occupancy;
    s_metrics.rx_high_water = d.rx_high_water;
    s_metrics.version = d.version;
    if (d.last_error != ESP_OK) s_metrics.last_error = d.last_error;
    if (d.cleanup_error != ESP_OK || d.cleanup_complete)
        s_metrics.cleanup_error = d.cleanup_error;
    s_metrics.rx_callbacks = d.rx_callbacks;
    s_metrics.rx_enqueued = d.rx_enqueued;
    s_metrics.rx_invalid = d.rx_invalid;
    s_metrics.rx_rejected = d.rx_rejected;
    s_metrics.rx_drops = d.rx_drops;
    s_metrics.tx_submitted = d.tx_submitted;
    s_metrics.tx_mac_success = d.tx_mac_success;
    s_metrics.tx_mac_fail = d.tx_mac_fail;
    s_metrics.tx_sdk_errors = d.tx_sdk_errors;
    s_metrics.tx_timeouts = d.tx_timeouts;
    s_metrics.tx_unexpected_callbacks = d.tx_unexpected_callbacks;
    s_metrics.tx_late_callbacks = d.tx_late_callbacks;
    s_metrics.last_rx_us = d.last_rx_us;
    s_metrics.last_tx_us = d.last_tx_us;
    s_metrics.last_tx_latency_us = d.last_tx_latency_us;
    s_metrics.max_tx_latency_us = d.max_tx_latency_us;
    /* ESP32 size_t is 32 bit. Internal and DMA pools overlap. */
    s_metrics.internal_before = (uint32_t)d.internal_before;
    s_metrics.internal_after_init = (uint32_t)d.internal_after_init;
    s_metrics.dma_before = (uint32_t)d.dma_before;
    s_metrics.dma_after_init = (uint32_t)d.dma_after_init;
    return d.state == HC_ESPNOW_READY;
}

bool hc_communication_service(void)
{
    if (!owner()) return false;
    const int64_t start = esp_timer_get_time();
    if (s_metrics.status == HC_SUBSYSTEM_READY) {
        const esp_err_t result = hc_espnow_service();
        hc_espnow_completion_t completion;
        if (hc_espnow_take_completion(&completion)) {
            inc(&s_metrics.tx_completions);
            s_tx_pending = false;
            /* No application receipt or retry here, including MAC_FAIL. */
        }
        if (result != ESP_OK) {
            fail_transport(result);
        } else {
            hc_espnow_rx_t rx;
            for (unsigned i = 0; i < HC_COMM_RX_BATCH && hc_espnow_receive(&rx); ++i) {
                /* Authenticate before any application service, including
                 * commands. Communication never executes power/settings. */
                uint8_t reply[ENP_STANDARD_MAX];
                size_t written = 0;
                hc_enp_ingress_t ingress;
                const int64_t now = esp_timer_get_time();
                hc_enp_rx_result_t handled = s_session.auth.ready && now >= 0 ?
                    hc_enp_session_receive(&s_session, &s_provisioning, &s_catalogue, &rx,
                                            (uint64_t)now, reply, sizeof(reply), &written,
                                            &ingress) : HC_ENP_RX_IGNORED;
                if (handled == HC_ENP_RX_ORDINARY && ingress.view.header.type == ENP_HEARTBEAT)
                    handled = hc_enp_session_heartbeat(&s_session, &s_provisioning, &ingress,
                        (uint64_t)now, reply, sizeof(reply), &written);
                else if (handled == HC_ENP_RX_ORDINARY &&
                    (ingress.view.header.type == ENP_REQUEST || ingress.view.header.type == ENP_SUBSCRIPTION))
                    handled = hc_enp_read_request(&s_session, &s_provisioning, &s_catalogue,
                        &ingress, (uint64_t)now, reply, sizeof(reply), &written);
                else if (handled == HC_ENP_RX_ORDINARY && ingress.view.header.type == ENP_COMMAND)
                    handled = hc_enp_command_request(&s_receipts,&s_session,&s_provisioning,
                        &ingress,(uint64_t)now,reply,sizeof(reply),&written);
                if (handled == HC_ENP_RX_ERROR) {
                    fail_transport(ESP_FAIL);
                    break;
                }
                if (handled == HC_ENP_RX_REPLY) {
                    const esp_err_t queued = queue_reply(rx.source,reply,written,(uint64_t)now);
                    if (reply[4] == ENP_HELLO)
                        ESP_LOGI("HC_COMM", "HELLO authenticated t=%" PRIu64
                                 " stage=%u enqueue=%d", rx.received_us,
                                 (unsigned)reply[ENP_HEADER_SIZE], (int)queued);
                } else if (handled != HC_ENP_RX_HANDLED) inc(&s_metrics.rx_unhandled);
            }
            if (!s_tx_pending && s_metrics.status==HC_SUBSYSTEM_READY) {
                const unsigned selected=s_count?select_tx():0;
                const hc_tx_priority_t limit=s_count?(hc_tx_priority_t)s_tx[selected].priority:HC_TX_CLASS_COUNT;
                uint8_t push_packet[ENP_STANDARD_MAX];
                unsigned push_peer=0;
                size_t push_length=0;
                const uint64_t push_now=(uint64_t)esp_timer_get_time();
                hc_enp_rx_result_t push=hc_enp_push_prepare(&s_session,&s_provisioning,push_now,
                    limit,&push_peer,push_packet,sizeof(push_packet),&push_length);
                if (push==HC_ENP_RX_REPLY) {
                    push=hc_enp_session_finalize(&s_session,&s_provisioning,push_peer,
                        (uint64_t)esp_timer_get_time(),push_packet,sizeof(push_packet),&push_length);
                    if (push==HC_ENP_RX_REPLY) {
                        const uint8_t *mac=s_provisioning.physical[s_provisioning.logical[push_peer].physical_index].mac;
                        const esp_err_t err=hc_espnow_send(mac,push_packet,push_length);
                        if (err==ESP_OK) s_tx_pending=true;
                        else {
                            inc(&s_metrics.tx_submission_rejected);
                            s_metrics.last_error=err;
                        }
                    } else inc(&s_metrics.tx_discarded);
                }
                if (push==HC_ENP_RX_ERROR) fail_transport(ESP_FAIL);
                else if (push==HC_ENP_RX_IGNORED && s_count) {
                hc_comm_tx_t *slot=&s_tx[selected];
                const uint64_t now=(uint64_t)esp_timer_get_time();
                size_t length=slot->length;
                hc_enp_rx_result_t final=HC_ENP_RX_REPLY;
                if (slot->priority!=HC_TX_RAW &&
                    (now<slot->queued_us || now-slot->queued_us>=HC_TX_REPLY_MAX_AGE_US))
                    final=HC_ENP_RX_IGNORED;
                else if (slot->draft)
                    final=hc_enp_session_finalize(&s_session,&s_provisioning,slot->peer_index,
                        now,slot->data,sizeof(slot->data),&length);
                s_tx_rr[slot->priority]=(uint8_t)((slot->peer_index+1u)%(HC_PROVISION_MAX_PEERS+1u));
                if (final==HC_ENP_RX_REPLY) {
                    const esp_err_t err=hc_espnow_send(slot->destination,slot->data,length);
                    if (err==ESP_OK) s_tx_pending=true;
                    else {
                        inc(&s_metrics.tx_submission_rejected);
                        s_metrics.last_error=err;
                    }
                } else inc(&s_metrics.tx_discarded);
                remove_tx(selected);
                if (final==HC_ENP_RX_ERROR) fail_transport(ESP_FAIL);
                }
            }
        }
    }

    if (s_radio_attempted && !collect_transport() &&
        s_metrics.status == HC_SUBSYSTEM_READY) {
        fail_transport(s_metrics.last_error != ESP_OK ? s_metrics.last_error : ESP_ERR_INVALID_STATE);
    }
    /* Stop only, not restart. A transient active-callback gate may require
     * another pass. Bound attempts and preserve owner/context until reset. */
    if (s_cleanup_needed && s_cleanup_attempts < 5U) {
        ++s_cleanup_attempts;
        const esp_err_t err = hc_espnow_stop();
        if (err != ESP_ERR_INVALID_STATE || s_cleanup_attempts == 5U)
            s_cleanup_needed = false;
        (void)collect_transport();
        if (err != ESP_OK) s_metrics.cleanup_error = err;
    }
    s_metrics.tx_occupancy = (uint8_t)s_count;
    const int64_t end = esp_timer_get_time();
    if (start < 0 || end < start) return false;
    /* Owner snapshot, independent of UART. Unprovisioned/failed radio has
     * no current peer records. Passive expiry is not a power command. */
    collect_session_counters();
    s_metrics.receipt_used=0;
    if (s_metrics.receipt_diagnostics_valid)
        for (unsigned i=0;i<HC_RECEIPT_CAPACITY;++i)
            if (s_receipts.records[i].length && (uint64_t)end>=s_receipts.records[i].stored_us &&
                (uint64_t)end-s_receipts.records[i].stored_us<HC_RECEIPT_LIFETIME_US)
                ++s_metrics.receipt_used;
    s_metrics.peer_count = s_metrics.status == HC_SUBSYSTEM_READY ? s_provisioning.logical_count : 0;
    memset(s_metrics.peers, 0, sizeof(s_metrics.peers));
    for (unsigned i = 0; i < s_metrics.peer_count && i < HC_COMM_PEER_METRIC_MAX; ++i) {
        const hc_enp_peer_session_t *peer = &s_session.peers[i];
        s_metrics.peers[i].device_id = s_provisioning.logical[i].id;
        s_metrics.peers[i].last_exchange_us = peer->last_exchange_us;
        s_metrics.peers[i].session_current = hc_enp_session_current(peer, (uint64_t)end);
        s_metrics.peers[i].availability = (uint8_t)hc_enp_session_availability(peer, (uint64_t)end);
        const hc_enp_peer_signal_t *signal=&s_session.metrics.signals[i];
        s_metrics.peers[i].rssi_valid=signal->valid;
        s_metrics.peers[i].rssi_dbm=signal->dbm;
        s_metrics.peers[i].rssi_us=signal->received_us;
        s_metrics.peers[i].rtt_count=peer->rtt_count;
        s_metrics.peers[i].rtt_sum_us=peer->rtt_sum_us;
        s_metrics.peers[i].rtt_min_us=peer->rtt_min_us;
        s_metrics.peers[i].rtt_max_us=peer->rtt_max_us;
        s_metrics.peers[i].rtt_last_us=peer->rtt_last_us;
    }
    const uint64_t duration = (uint64_t)(end - start);
    if (duration > s_metrics.max_service_us) s_metrics.max_service_us = duration;
    s_metrics.timestamp_us = end;
    s_metrics.valid = true;
    return hc_tasks_publish_communication_metrics(&s_metrics);
}

/* Only used while outputs are locked at startup (or ABORT).
 * A completed error with confirmed cleanup can remain an optional failure.
 * Uncertain cleanup must not allow the startup barrier to release. */
static bool stop_prepared_radio(void)
{
    if (!s_radio_attempted) return true;
    hc_espnow_diagnostics_t d;
    if (hc_espnow_get_diagnostics(&d) && d.cleanup_complete) return true;
    for (unsigned attempt = 0; attempt < 5U; ++attempt) {
        const esp_err_t err = hc_espnow_stop();
        if (err == ESP_OK && hc_espnow_get_diagnostics(&d) && d.cleanup_complete)
            return true;
        if (err != ESP_ERR_INVALID_STATE) break;
        if (attempt + 1U < 5U) vTaskDelay(1);
    }
    return false;
}

static void park(void)
{
    /* No deletion: callbacks and Monitor may retain the task handle. */
    for (;;) vTaskSuspend(NULL);
}

void hc_task_communication_entry(void *parameters)
{
    (void)parameters;
    const hc_task_id_t id = HC_TASK_COMMUNICATION;
    if (!hc_tasks_mark_entry_started(id) || !hc_bootstrap_acknowledge_task(id) ||
        !hc_bootstrap_wait_prepare(id)) {
        hc_tasks_mark_aborted(id);
        park();
    }
    /* NVS, Wi-Fi/PHY and ESP-NOW may block mandatory owners on CPU0.
     * Complete them during PREPARE, before progress deadlines are armed.
     * Absent configuration stays off; invalid data never starts radio. */
    uint8_t mac[HC_ESPNOW_MAC_SIZE];
    if (hc_provisioning_read_mac(mac) == ESP_OK)
        ESP_LOGI("HC_COMM", "STA MAC=%02x:%02x:%02x:%02x:%02x:%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    esp_err_t provision = hc_provisioning_load(&s_provisioning);
    if (provision == ESP_OK &&
        (s_provisioning.device_type != 1 || s_provisioning.role != HC_ROLE_EXECUTOR))
        provision = ESP_ERR_INVALID_ARG;
    const bool configured = provision == ESP_OK;
    if (!hc_communication_init(configured ? s_provisioning.pmk : NULL,
                               configured ? s_provisioning.physical : NULL,
                               configured ? s_provisioning.physical_count : 0)) {
        hc_provisioning_clear(&s_provisioning);
        hc_tasks_mark_optional_failed(id);
        park();
    }
    if (configured && s_metrics.status == HC_SUBSYSTEM_READY) {
        hc_espnow_diagnostics_t radio;
        if (!hc_espnow_get_diagnostics(&radio) ||
            memcmp(radio.mac, s_provisioning.mac, HC_ESPNOW_MAC_SIZE) ||
            !prepare_catalogue() || !hc_enp_session_init(&s_session)) {
            fail_transport(ESP_ERR_INVALID_STATE);
        } else s_session.defer_tx=true;
    }
    hc_provisioning_clear_radio_keys(&s_provisioning);
    if (!configured || s_metrics.status != HC_SUBSYSTEM_READY)
        hc_provisioning_clear(&s_provisioning);
    if (provision != ESP_OK && provision != ESP_ERR_NOT_FOUND) {
        s_metrics.status = HC_SUBSYSTEM_FAILED;
        s_metrics.last_error = provision;
    }
    if (s_radio_attempted && s_metrics.status == HC_SUBSYSTEM_FAILED) {
        if (!stop_prepared_radio()) {
            ESP_LOGE("HC_COMM", "Radio PREPARE cleanup uncertain; RELEASE prohibited");
            hc_tasks_mark_optional_failed(id);
            park(); /* No PREPARED bit; bootstrap ABORTs on timeout. */
        }
        s_cleanup_needed = false;
    }
    ESP_LOGI("HC_COMM", "PREPARE complete; provisioning=%s radio status=%d",
             configured ? "PRESENT" : provision == ESP_ERR_NOT_FOUND ? "ABSENT" : "INVALID",
             (int)s_metrics.status);
    if (!hc_bootstrap_mark_prepared(id) || !hc_bootstrap_wait_task_release(id) ||
        !hc_bootstrap_mark_operation(id)) {
        const bool stopped = stop_prepared_radio();
        hc_enp_session_deinit(&s_session);
        hc_provisioning_clear(&s_provisioning);
        if (!stopped) ESP_LOGE("HC_COMM", "Aborted radio cleanup uncertain; owner retained");
        hc_tasks_mark_aborted(id);
        park();
    }
    if (!hc_tasks_progress_start(id)) {
        hc_enp_session_deinit(&s_session);
        hc_provisioning_clear(&s_provisioning);
        hc_tasks_mark_optional_failed(id);
        park();
    }
    ESP_LOGI("HC_COMM", "Service owner released; provisioning=%s radio status=%d",
             configured ? "PRESENT" : provision == ESP_ERR_NOT_FOUND ? "ABSENT" : "INVALID",
             (int)s_metrics.status);
    for (;;) {
        if (!hc_communication_service() || !hc_tasks_progress_complete(id)) {
            hc_tasks_mark_optional_failed(id);
            ESP_LOGE("HC_COMM", "Optional service failed; owner retained");
            park();
        }
        /* Ensure a blocking tick even with an always-pending RX notification.
         * At 100 Hz, 1 + 4 ticks gives the approved nominal 50 ms wait bound. */
        vTaskDelay(1);
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(HC_COMM_SERVICE_MS) - 1U);
    }
}
