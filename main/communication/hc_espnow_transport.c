#include "hc_espnow_transport.h"
#include "communication_config.h"

#include <string.h>
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "mbedtls/platform_util.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

_Static_assert(HC_ESPNOW_MAC_SIZE == ESP_NOW_ETH_ALEN &&
               HC_ESPNOW_RADIO_KEY_SIZE == ESP_NOW_KEY_LEN &&
               HC_ESPNOW_MAX_PEERS <= ESP_NOW_MAX_TOTAL_PEER_NUM &&
               ENP_STANDARD_MAX == ESP_NOW_MAX_DATA_LEN, "ESP-NOW ABI/limit mismatch");

typedef enum { TX_IDLE, TX_PENDING, TX_COMPLETE, TX_LOCKED } tx_phase_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_owner;
static bool s_attempted, s_wifi_initialized, s_wifi_started, s_now_initialized;
static bool s_rx_registered, s_tx_registered, s_cleanup_attempted;
static QueueHandle_t s_rx_queue;
static StaticQueue_t s_rx_queue_control;
static hc_espnow_rx_t s_rx_storage[HC_ESPNOW_RX_DEPTH];
/* Immutable from READY until reset; no callback retains SDK pointers. */
static uint8_t s_peers[HC_ESPNOW_MAX_PEERS][HC_ESPNOW_MAC_SIZE];
static size_t s_peer_count;
static unsigned s_callbacks_active;
static tx_phase_t s_tx_phase;
static hc_espnow_completion_t s_completion;
static hc_espnow_diagnostics_t s_diag;

static void inc(uint64_t *value)
{
    if (*value != UINT64_MAX) ++*value;
}

static bool nonzero(const uint8_t *data, size_t n)
{
    uint8_t bits = 0;
    for (size_t i = 0; i < n; ++i) bits |= data[i];
    return bits != 0;
}

static bool unicast(const uint8_t *mac)
{
    return mac && !(mac[0] & 1u) && nonzero(mac, HC_ESPNOW_MAC_SIZE);
}

static bool known_peer(const uint8_t *mac)
{
    if (!unicast(mac)) return false;
    for (size_t i = 0; i < s_peer_count; ++i) {
        if (memcmp(mac, s_peers[i], HC_ESPNOW_MAC_SIZE) == 0) return true;
    }
    return false;
}

static bool credentials_valid(const uint8_t *pmk, const hc_espnow_peer_t *peers,
                              size_t count)
{
    if (!pmk || !peers || count == 0 || count > HC_ESPNOW_MAX_PEERS ||
        !nonzero(pmk, HC_ESPNOW_RADIO_KEY_SIZE)) return false;
    for (size_t i = 0; i < count; ++i) {
        if (!unicast(peers[i].mac) || !nonzero(peers[i].lmk, HC_ESPNOW_RADIO_KEY_SIZE) ||
            memcmp(pmk, peers[i].lmk, HC_ESPNOW_RADIO_KEY_SIZE) == 0) return false;
        for (size_t j = 0; j < i; ++j) {
            if (memcmp(peers[i].mac, peers[j].mac, HC_ESPNOW_MAC_SIZE) == 0 ||
                memcmp(peers[i].lmk, peers[j].lmk, HC_ESPNOW_RADIO_KEY_SIZE) == 0) return false;
        }
    }
    return true;
}

static bool owner(void)
{
    return s_owner && xTaskGetCurrentTaskHandle() == s_owner;
}

/* Gate and active count protect the notification target. Queue/context are
 * static even if SDK unregister/deinit fails or a late callback arrives.
 * Never call a queue, notification or SDK API under the spinlock. */
static void callback_done(bool notify)
{
    if (notify) xTaskNotifyGive(s_owner);
    portENTER_CRITICAL(&s_lock);
    --s_callbacks_active;
    portEXIT_CRITICAL(&s_lock);
}

static void rx_cb(const esp_now_recv_info_t *info, const uint8_t *data, int length)
{
    portENTER_CRITICAL(&s_lock);
    if (s_diag.state != HC_ESPNOW_READY) {
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    inc(&s_diag.rx_callbacks);
    if (!info || !data || !info->src_addr || !info->des_addr ||
        length <= 0 || length > ENP_STANDARD_MAX) {
        inc(&s_diag.rx_invalid);
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    if (!known_peer(info->src_addr) ||
        memcmp(info->des_addr, s_diag.mac, HC_ESPNOW_MAC_SIZE) != 0) {
        inc(&s_diag.rx_rejected);
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    ++s_callbacks_active;
    portEXIT_CRITICAL(&s_lock);

    hc_espnow_rx_t record = {0};
    record.received_us = (uint64_t)esp_timer_get_time();
    record.length = (uint16_t)length;
    memcpy(record.source, info->src_addr, HC_ESPNOW_MAC_SIZE);
    memcpy(record.destination, info->des_addr, HC_ESPNOW_MAC_SIZE);
    if (info->rx_ctrl) {
        record.rssi_dbm = info->rx_ctrl->rssi;
        record.rssi_valid = true;
    }
    memcpy(record.data, data, (size_t)length);
    const bool queued = xQueueSend(s_rx_queue, &record, 0) == pdPASS;
    const UBaseType_t occupancy = uxQueueMessagesWaiting(s_rx_queue);
    portENTER_CRITICAL(&s_lock);
    if (queued) {
        inc(&s_diag.rx_enqueued);
        s_diag.last_rx_us = record.received_us;
        s_diag.rx_time_valid = true;
        if (occupancy > s_diag.rx_high_water) s_diag.rx_high_water = (uint8_t)occupancy;
    } else {
        inc(&s_diag.rx_drops);
    }
    portEXIT_CRITICAL(&s_lock);
    callback_done(queued);
}

static bool deadline_expired(uint64_t now)
{
    return now < s_completion.submitted_us ||
           now - s_completion.submitted_us >= HC_ESPNOW_TX_TIMEOUT_US;
}

/* Locked helpers: terminal records are not overwritten by late callbacks. */
static void lock_tx(esp_err_t error)
{
    s_tx_phase = TX_LOCKED;
    s_diag.tx_locked = true;
    s_diag.tx_in_flight = false;
    s_diag.state = HC_ESPNOW_FAILED;
    s_diag.last_error = error;
}

static void uncertain_completion(uint64_t now, hc_espnow_tx_outcome_t outcome)
{
    s_completion.completed_us = now;
    s_completion.outcome = outcome;
    s_diag.completion_pending = true;
    if (outcome == HC_ESPNOW_TX_TIMEOUT) inc(&s_diag.tx_timeouts);
    lock_tx(outcome == HC_ESPNOW_TX_TIMEOUT ? ESP_ERR_TIMEOUT : ESP_ERR_INVALID_STATE);
}

static void tx_cb(const esp_now_send_info_t *info, esp_now_send_status_t status)
{
    const uint64_t now = (uint64_t)esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    if (s_diag.state != HC_ESPNOW_READY) {
        if (s_tx_phase == TX_LOCKED) inc(&s_diag.tx_late_callbacks);
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    ++s_callbacks_active;
    if (s_tx_phase != TX_PENDING) {
        inc(&s_diag.tx_unexpected_callbacks);
        lock_tx(ESP_ERR_INVALID_STATE);
    } else if (!info || !info->des_addr || info->ifidx != WIFI_IF_STA ||
               memcmp(info->des_addr, s_completion.destination, HC_ESPNOW_MAC_SIZE) != 0 ||
               (status != ESP_NOW_SEND_SUCCESS && status != ESP_NOW_SEND_FAIL)) {
        inc(&s_diag.tx_unexpected_callbacks);
        uncertain_completion(now, HC_ESPNOW_TX_UNCERTAIN);
    } else if (deadline_expired(now)) {
        inc(&s_diag.tx_late_callbacks);
        uncertain_completion(now, HC_ESPNOW_TX_TIMEOUT);
    } else {
        const uint64_t latency = now - s_completion.submitted_us;
        s_completion.completed_us = now;
        s_completion.outcome = status == ESP_NOW_SEND_SUCCESS ?
            HC_ESPNOW_MAC_SUCCESS : HC_ESPNOW_MAC_FAIL;
        if (status == ESP_NOW_SEND_SUCCESS) inc(&s_diag.tx_mac_success);
        else inc(&s_diag.tx_mac_fail);
        s_diag.last_tx_latency_us = latency;
        if (latency > s_diag.max_tx_latency_us) s_diag.max_tx_latency_us = latency;
        s_diag.tx_latency_valid = true;
        s_diag.completion_pending = true;
        s_diag.tx_in_flight = false;
        s_tx_phase = TX_COMPLETE;
    }
    portEXIT_CRITICAL(&s_lock);
    callback_done(true);
}

static void retain_error(esp_err_t *first, esp_err_t result)
{
    if (*first == ESP_OK && result != ESP_OK) *first = result;
}

/* Explicit reverse-order cleanup. If a parent cannot be released, retain
 * it rather than claim successful cleanup. No automatic retry or restart. */
static esp_err_t cleanup(void)
{
    if (s_cleanup_attempted) return s_diag.cleanup_error;
    s_cleanup_attempted = true;
    esp_err_t first = ESP_OK, err;
    if (s_rx_registered) {
        err = esp_now_unregister_recv_cb();
        retain_error(&first, err);
        if (err == ESP_OK) s_rx_registered = false;
    }
    if (s_tx_registered) {
        err = esp_now_unregister_send_cb();
        retain_error(&first, err);
        if (err == ESP_OK) s_tx_registered = false;
    }
    if (s_now_initialized) {
        err = esp_now_deinit();
        retain_error(&first, err);
        if (err == ESP_OK) {
            s_now_initialized = s_rx_registered = s_tx_registered = false;
        }
    }
    if (!s_now_initialized && s_wifi_started) {
        err = esp_wifi_stop();
        retain_error(&first, err);
        if (err == ESP_OK) s_wifi_started = false;
    }
    if (!s_now_initialized && !s_wifi_started && s_wifi_initialized) {
        err = esp_wifi_deinit();
        retain_error(&first, err);
        if (err == ESP_OK) s_wifi_initialized = false;
    }
    const size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t dma = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    portENTER_CRITICAL(&s_lock);
    s_diag.cleanup_error = first;
    s_diag.cleanup_complete = !s_now_initialized && !s_wifi_started && !s_wifi_initialized &&
                              first == ESP_OK;
    s_diag.radio_config_valid = false;
    if (!s_now_initialized) s_diag.registered_peers = s_diag.encrypted_peers = 0;
    s_diag.internal_after_stop = internal;
    s_diag.dma_after_stop = dma;
    s_diag.stop_heap_valid = s_diag.cleanup_complete;
    portEXIT_CRITICAL(&s_lock);
    return first;
}

static esp_err_t init_failed(hc_espnow_stage_t stage, esp_err_t error)
{
    portENTER_CRITICAL(&s_lock);
    s_diag.state = HC_ESPNOW_FAILED;
    s_diag.failed_stage = stage;
    s_diag.last_error = error;
    portEXIT_CRITICAL(&s_lock);
    (void)cleanup();
    return error;
}

esp_err_t hc_espnow_start(const uint8_t pmk[HC_ESPNOW_RADIO_KEY_SIZE],
                          const hc_espnow_peer_t *peers, size_t count)
{
    /* Single designated owner; no concurrent start calls are supported. */
    if (s_attempted) return ESP_ERR_INVALID_STATE;
    s_owner = xTaskGetCurrentTaskHandle();
    if (!s_owner) return ESP_ERR_INVALID_STATE;
    s_attempted = true;
    s_diag.state = HC_ESPNOW_INITIALIZING;
    s_diag.rx_capacity = HC_ESPNOW_RX_DEPTH;
    s_diag.internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_diag.dma_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!credentials_valid(pmk, peers, count)) {
        return init_failed(HC_ESPNOW_STAGE_CONFIG, ESP_ERR_INVALID_ARG);
    }
    s_rx_queue = xQueueCreateStatic(HC_ESPNOW_RX_DEPTH, sizeof(hc_espnow_rx_t),
                                  (uint8_t *)s_rx_storage, &s_rx_queue_control);
    if (!s_rx_queue) return init_failed(HC_ESPNOW_STAGE_QUEUE, ESP_ERR_NO_MEM);

    esp_err_t err;
#define CHECK(stage, call) do { err = (call); if (err != ESP_OK) return init_failed((stage), err); } while (0)
    /* SDK PHY calibration can use NVS. Never erase a partition on failure. */
    CHECK(HC_ESPNOW_STAGE_NVS, nvs_flash_init());
    CHECK(HC_ESPNOW_STAGE_NETIF, esp_netif_init());
    CHECK(HC_ESPNOW_STAGE_EVENT_LOOP, esp_event_loop_create_default());
    wifi_init_config_t wifi = WIFI_INIT_CONFIG_DEFAULT();
    wifi.nvs_enable = 0;
    wifi.sta_disconnected_pm = false;
    CHECK(HC_ESPNOW_STAGE_WIFI_INIT, esp_wifi_init(&wifi));
    s_wifi_initialized = true;
    CHECK(HC_ESPNOW_STAGE_WIFI_CONFIG, esp_wifi_set_storage(WIFI_STORAGE_RAM));
    CHECK(HC_ESPNOW_STAGE_WIFI_CONFIG, esp_wifi_set_mode(WIFI_MODE_STA));
    CHECK(HC_ESPNOW_STAGE_WIFI_CONFIG, esp_wifi_set_country_code(HC_ESPNOW_COUNTRY_CODE, false));
    CHECK(HC_ESPNOW_STAGE_WIFI_START, esp_wifi_start());
    s_wifi_started = true;
    CHECK(HC_ESPNOW_STAGE_RADIO_CONFIG, esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20));
    CHECK(HC_ESPNOW_STAGE_RADIO_CONFIG, esp_wifi_set_ps(WIFI_PS_NONE));
    CHECK(HC_ESPNOW_STAGE_RADIO_CONFIG, esp_wifi_set_channel(HC_ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE));

    wifi_mode_t mode;
    wifi_bandwidth_t bandwidth;
    wifi_ps_type_t ps;
    wifi_second_chan_t second;
    char country[3];
    CHECK(HC_ESPNOW_STAGE_RADIO_CONFIG, esp_wifi_get_mode(&mode));
    CHECK(HC_ESPNOW_STAGE_RADIO_CONFIG, esp_wifi_get_bandwidth(WIFI_IF_STA, &bandwidth));
    CHECK(HC_ESPNOW_STAGE_RADIO_CONFIG, esp_wifi_get_ps(&ps));
    CHECK(HC_ESPNOW_STAGE_RADIO_CONFIG, esp_wifi_get_channel(&s_diag.channel, &second));
    CHECK(HC_ESPNOW_STAGE_RADIO_CONFIG, esp_wifi_get_country_code(country));
    CHECK(HC_ESPNOW_STAGE_RADIO_CONFIG, esp_wifi_get_mac(WIFI_IF_STA, s_diag.mac));
    if (mode != WIFI_MODE_STA || bandwidth != WIFI_BW_HT20 || ps != WIFI_PS_NONE ||
        s_diag.channel != HC_ESPNOW_CHANNEL || second != WIFI_SECOND_CHAN_NONE ||
        memcmp(country, HC_ESPNOW_COUNTRY_CODE, 2) != 0 || !unicast(s_diag.mac)) {
        return init_failed(HC_ESPNOW_STAGE_RADIO_CONFIG, ESP_ERR_INVALID_STATE);
    }

    CHECK(HC_ESPNOW_STAGE_NOW_INIT, esp_now_init());
    s_now_initialized = true;
    CHECK(HC_ESPNOW_STAGE_NOW_INIT, esp_now_get_version(&s_diag.version));
    CHECK(HC_ESPNOW_STAGE_PMK, esp_now_set_pmk(pmk));
    for (size_t i = 0; i < count; ++i) {
        if (memcmp(peers[i].mac, s_diag.mac, HC_ESPNOW_MAC_SIZE) == 0) {
            return init_failed(HC_ESPNOW_STAGE_PEERS, ESP_ERR_INVALID_ARG);
        }
        esp_now_peer_info_t peer = {0};
        memcpy(peer.peer_addr, peers[i].mac, HC_ESPNOW_MAC_SIZE);
        memcpy(peer.lmk, peers[i].lmk, HC_ESPNOW_RADIO_KEY_SIZE);
        peer.channel = HC_ESPNOW_CHANNEL;
        peer.ifidx = WIFI_IF_STA;
        peer.encrypt = true;
        err = esp_now_add_peer(&peer);
        mbedtls_platform_zeroize(&peer, sizeof(peer));
        if (err != ESP_OK) return init_failed(HC_ESPNOW_STAGE_PEERS, err);
        memcpy(s_peers[i], peers[i].mac, HC_ESPNOW_MAC_SIZE);
    }
    esp_now_peer_num_t registered;
    CHECK(HC_ESPNOW_STAGE_PEERS, esp_now_get_peer_num(&registered));
    if (registered.total_num != (int)count || registered.encrypt_num != (int)count) {
        return init_failed(HC_ESPNOW_STAGE_PEERS, ESP_ERR_INVALID_STATE);
    }
    s_peer_count = count;
    s_diag.registered_peers = s_diag.encrypted_peers = (uint8_t)count;
    CHECK(HC_ESPNOW_STAGE_CALLBACKS, esp_now_register_recv_cb(rx_cb));
    s_rx_registered = true;
    CHECK(HC_ESPNOW_STAGE_CALLBACKS, esp_now_register_send_cb(tx_cb));
    s_tx_registered = true;
#undef CHECK

    const size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t dma = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    portENTER_CRITICAL(&s_lock);
    s_diag.internal_after_init = internal;
    s_diag.dma_after_init = dma;
    s_diag.country_code[0] = country[0];
    s_diag.country_code[1] = country[1];
    s_diag.country_code[2] = '\0';
    s_diag.bandwidth_mhz = 20;
    s_diag.power_save_disabled = true;
    s_diag.init_heap_valid = true;
    s_diag.radio_config_valid = true;
    s_diag.state = HC_ESPNOW_READY;
    portEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}

esp_err_t hc_espnow_send(const uint8_t destination[HC_ESPNOW_MAC_SIZE],
                         const uint8_t *data, size_t length)
{
    if (!owner()) return ESP_ERR_INVALID_STATE;
    if (!destination || !data || length == 0 || length > ENP_STANDARD_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint64_t now = (uint64_t)esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    if (s_diag.state != HC_ESPNOW_READY || s_tx_phase != TX_IDLE) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (!known_peer(destination)) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_ARG;
    }
    /* Publish context before calling SDK: callback may arrive before return. */
    s_completion = (hc_espnow_completion_t){.submitted_us = now};
    memcpy(s_completion.destination, destination, HC_ESPNOW_MAC_SIZE);
    s_tx_phase = TX_PENDING;
    s_diag.tx_in_flight = true;
    portEXIT_CRITICAL(&s_lock);

    const esp_err_t err = esp_now_send(destination, data, length);
    portENTER_CRITICAL(&s_lock);
    if (err == ESP_OK) {
        inc(&s_diag.tx_submitted);
        s_diag.last_tx_us = now;
        s_diag.tx_time_valid = true;
    } else {
        inc(&s_diag.tx_sdk_errors);
        s_diag.last_error = err;
        /* SDK explicitly permits retry after NO_MEM; no implicit retry here.
         * All other errors or contradictory callback/error lock the context. */
        if (err == ESP_ERR_ESPNOW_NO_MEM && s_tx_phase == TX_PENDING) {
            s_tx_phase = TX_IDLE;
            s_diag.tx_in_flight = false;
        } else {
            s_diag.completion_pending = false;
            lock_tx(err);
        }
    }
    portEXIT_CRITICAL(&s_lock);
    return err;
}

bool hc_espnow_receive(hc_espnow_rx_t *record)
{
    if (!owner() || !record) return false;
    portENTER_CRITICAL(&s_lock);
    const bool ready = s_diag.state == HC_ESPNOW_READY;
    portEXIT_CRITICAL(&s_lock);
    return ready && xQueueReceive(s_rx_queue, record, 0) == pdPASS;
}

bool hc_espnow_take_completion(hc_espnow_completion_t *completion)
{
    if (!owner() || !completion) return false;
    portENTER_CRITICAL(&s_lock);
    const bool available = s_diag.completion_pending;
    if (available) {
        *completion = s_completion;
        s_diag.completion_pending = false;
        if (s_tx_phase == TX_COMPLETE) s_tx_phase = TX_IDLE;
    }
    portEXIT_CRITICAL(&s_lock);
    return available;
}

esp_err_t hc_espnow_service(void)
{
    if (!owner()) return ESP_ERR_INVALID_STATE;
    const uint64_t now = (uint64_t)esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    if (s_diag.state == HC_ESPNOW_READY && s_tx_phase == TX_PENDING && deadline_expired(now)) {
        uncertain_completion(now, HC_ESPNOW_TX_TIMEOUT);
    }
    const esp_err_t result = s_diag.state == HC_ESPNOW_READY ? ESP_OK :
        (s_diag.state == HC_ESPNOW_FAILED ? s_diag.last_error : ESP_ERR_INVALID_STATE);
    portEXIT_CRITICAL(&s_lock);
    return result;
}

esp_err_t hc_espnow_stop(void)
{
    if (!owner()) return ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&s_lock);
    if (s_diag.state == HC_ESPNOW_INITIALIZING || s_tx_phase == TX_PENDING) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    const bool failed = s_diag.state == HC_ESPNOW_FAILED || s_tx_phase == TX_LOCKED;
    s_diag.state = HC_ESPNOW_STOPPING;
    const bool quiescent = s_callbacks_active == 0;
    portEXIT_CRITICAL(&s_lock);
    if (!quiescent) return ESP_ERR_INVALID_STATE; /* retry stop, not start */
    const esp_err_t err = cleanup();
    portENTER_CRITICAL(&s_lock);
    s_diag.state = failed || err != ESP_OK ? HC_ESPNOW_FAILED : HC_ESPNOW_STOPPED;
    portEXIT_CRITICAL(&s_lock);
    return err;
}

bool hc_espnow_get_diagnostics(hc_espnow_diagnostics_t *copy)
{
    if (!owner() || !copy) return false;
    portENTER_CRITICAL(&s_lock);
    *copy = s_diag;
    portEXIT_CRITICAL(&s_lock);
    if (s_rx_queue) copy->rx_occupancy = (uint8_t)uxQueueMessagesWaiting(s_rx_queue);
    return true;
}
