#include "espnow_sdk_mock.h"
#include "hc_espnow_transport.h"
#include "communication_config.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Single-threaded callback scheduling, including callback-before-return.
 * Actual SMP, callback teardown and RF remain target qualification items. */
static unsigned lock_depth, init_step, fail_step, notifications, sends, peer_count;
static unsigned cleanup_calls, cleanup_fail, cleanup_order[5];
static bool wifi_initialized, wifi_started, now_initialized;
static bool bad_readback, bad_peer_count, early_callback;
static esp_err_t send_error;
static int64_t clock_us = 1000000;
static int owner_token, other_token;
static TaskHandle_t current_task = &owner_token;
static uint8_t local_mac[6] = {2, 0, 0, 0, 0, 1};
static uint8_t unknown_mac[6] = {2, 0, 0, 0, 0, 99};
static uint8_t broadcast[6] = {255,255,255,255,255,255};
static uint8_t pmk[16] = {1};
static hc_espnow_peer_t peers[6];
static esp_now_recv_cb_t rx_handler;
static esp_now_send_cb_t tx_handler;
static esp_now_recv_cb_t retained_rx;
static esp_now_send_cb_t retained_tx;

static esp_err_t step(void)
{
    assert(lock_depth == 0);
    return ++init_step == fail_step ? MOCK_FAILURE : ESP_OK;
}

void portENTER_CRITICAL(portMUX_TYPE *lock) { assert(lock); assert(lock_depth++ == 0); }
void portEXIT_CRITICAL(portMUX_TYPE *lock) { assert(lock); assert(lock_depth-- == 1); }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { assert(!lock_depth); return current_task; }
BaseType_t xTaskNotifyGive(TaskHandle_t task)
{
    assert(!lock_depth && task == &owner_token);
    ++notifications;
    return pdPASS;
}
QueueHandle_t xQueueCreateStatic(UBaseType_t depth, UBaseType_t item,
                                uint8_t *storage, StaticQueue_t *queue)
{
    if (step() != ESP_OK) return NULL;
    assert(depth == 8 && item == sizeof(hc_espnow_rx_t));
    *queue = (StaticQueue_t){.depth = depth, .item = item, .storage = storage};
    return queue;
}
BaseType_t xQueueSend(QueueHandle_t q, const void *data, unsigned wait)
{
    assert(!lock_depth && q && data && wait == 0);
    if (q->count == q->depth) return 0;
    memcpy(q->storage + ((q->read + q->count) % q->depth) * q->item, data, q->item);
    ++q->count;
    return pdPASS;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *data, unsigned wait)
{
    assert(!lock_depth && q && data && wait == 0);
    if (!q->count) return 0;
    memcpy(data, q->storage + q->read * q->item, q->item);
    q->read = (q->read + 1) % q->depth;
    --q->count;
    return pdPASS;
}
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) { assert(!lock_depth && q); return q->count; }
int64_t esp_timer_get_time(void) { assert(!lock_depth); return clock_us; }
size_t heap_caps_get_free_size(uint32_t caps)
{
    assert(!lock_depth && (caps & MALLOC_CAP_INTERNAL));
    return wifi_initialized ? 150000 : 200000;
}
esp_err_t nvs_flash_init(void) { return step(); }
esp_err_t esp_netif_init(void) { return step(); }
esp_err_t esp_event_loop_create_default(void) { return step(); }
esp_err_t esp_wifi_init(const wifi_init_config_t *c)
{
    assert(c && c->nvs_enable == 0 && !c->sta_disconnected_pm);
    esp_err_t r = step(); if (r == ESP_OK) wifi_initialized = true; return r;
}
esp_err_t esp_wifi_set_storage(wifi_storage_t storage) { assert(storage == WIFI_STORAGE_RAM); return step(); }
esp_err_t esp_wifi_set_mode(wifi_mode_t mode) { assert(mode == WIFI_MODE_STA); return step(); }
esp_err_t esp_wifi_set_country_code(const char *code, bool automatic)
{
    assert(strcmp(code, "DE") == 0 && !automatic); return step();
}
esp_err_t esp_wifi_start(void)
{
    assert(wifi_initialized); esp_err_t r = step(); if (r == ESP_OK) wifi_started = true; return r;
}
esp_err_t esp_wifi_set_bandwidth(wifi_interface_t i, wifi_bandwidth_t bw)
{ assert(wifi_started && i == WIFI_IF_STA && bw == WIFI_BW_HT20); return step(); }
esp_err_t esp_wifi_set_ps(wifi_ps_type_t ps) { assert(ps == WIFI_PS_NONE); return step(); }
esp_err_t esp_wifi_set_channel(uint8_t c, wifi_second_chan_t second)
{ assert(wifi_started && c == 6 && second == WIFI_SECOND_CHAN_NONE); return step(); }
esp_err_t esp_wifi_get_mode(wifi_mode_t *p) { *p = WIFI_MODE_STA; return step(); }
esp_err_t esp_wifi_get_bandwidth(wifi_interface_t i, wifi_bandwidth_t *p)
{ assert(i == WIFI_IF_STA); *p = WIFI_BW_HT20; return step(); }
esp_err_t esp_wifi_get_ps(wifi_ps_type_t *p) { *p = WIFI_PS_NONE; return step(); }
esp_err_t esp_wifi_get_channel(uint8_t *c, wifi_second_chan_t *s)
{ *c = bad_readback ? 1 : 6; *s = WIFI_SECOND_CHAN_NONE; return step(); }
esp_err_t esp_wifi_get_country_code(char *c) { memcpy(c, "DE", 3); return step(); }
esp_err_t esp_wifi_get_mac(wifi_interface_t i, uint8_t *mac)
{ assert(i == WIFI_IF_STA); memcpy(mac, local_mac, 6); return step(); }
esp_err_t esp_now_init(void)
{
    assert(wifi_started); esp_err_t r = step(); if (r == ESP_OK) now_initialized = true; return r;
}
esp_err_t esp_now_get_version(uint32_t *p) { *p = 2; return step(); }
esp_err_t esp_now_set_pmk(const uint8_t *p) { assert(now_initialized && memcmp(p, pmk, 16) == 0); return step(); }
esp_err_t esp_now_add_peer(const esp_now_peer_info_t *p)
{
    assert(now_initialized && p->encrypt && p->channel == 6 && p->ifidx == WIFI_IF_STA);
    assert(peer_count < 6 && memcmp(p->peer_addr, peers[peer_count].mac, 6) == 0);
    assert(memcmp(p->lmk, peers[peer_count].lmk, 16) == 0);
    esp_err_t r = step(); if (r == ESP_OK) ++peer_count; return r;
}
esp_err_t esp_now_get_peer_num(esp_now_peer_num_t *p)
{
    p->total_num = (int)peer_count;
    p->encrypt_num = (int)peer_count - (bad_peer_count ? 1 : 0);
    return step();
}
esp_err_t esp_now_register_recv_cb(esp_now_recv_cb_t cb)
{
    esp_err_t r = step(); if (r == ESP_OK) rx_handler = retained_rx = cb; return r;
}
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t cb)
{
    esp_err_t r = step(); if (r == ESP_OK) tx_handler = retained_tx = cb; return r;
}
static esp_err_t cleanup_step(unsigned stage)
{
    assert(!lock_depth && cleanup_calls < 5);
    if (cleanup_calls) assert(cleanup_order[cleanup_calls - 1] < stage);
    cleanup_order[cleanup_calls++] = stage;
    return stage == cleanup_fail ? MOCK_FAILURE : ESP_OK;
}
esp_err_t esp_now_unregister_recv_cb(void)
{ assert(rx_handler); esp_err_t r = cleanup_step(1); if (!r) rx_handler = NULL; return r; }
esp_err_t esp_now_unregister_send_cb(void)
{ assert(tx_handler); esp_err_t r = cleanup_step(2); if (!r) tx_handler = NULL; return r; }
esp_err_t esp_now_deinit(void)
{
    assert(now_initialized);
    esp_err_t r = cleanup_step(3);
    if (!r) { now_initialized = false; peer_count = 0; rx_handler = NULL; tx_handler = NULL; }
    return r;
}
esp_err_t esp_wifi_stop(void)
{
    assert(!now_initialized && wifi_started);
    esp_err_t r = cleanup_step(4); if (!r) wifi_started = false; return r;
}
esp_err_t esp_wifi_deinit(void)
{
    assert(!wifi_started && wifi_initialized);
    esp_err_t r = cleanup_step(5); if (!r) wifi_initialized = false; return r;
}
static void complete(uint8_t *mac, wifi_interface_t iface, esp_now_send_status_t status)
{
    assert(retained_tx);
    esp_now_send_info_t info = {.des_addr = mac, .src_addr = local_mac, .ifidx = iface};
    retained_tx(&info, status);
}
esp_err_t esp_now_send(const uint8_t *mac, const uint8_t *data, size_t length)
{
    assert(!lock_depth && now_initialized && mac && data && length > 0 && length <= 250);
    ++sends;
    if (early_callback) { clock_us += 10; complete((uint8_t *)mac, WIFI_IF_STA, ESP_NOW_SEND_SUCCESS); }
    return send_error;
}

static hc_espnow_diagnostics_t diag(void)
{
    hc_espnow_diagnostics_t d;
    assert(hc_espnow_get_diagnostics(&d));
    return d;
}
static void start(void)
{
    assert(hc_espnow_start(pmk, peers, 6) == ESP_OK);
    hc_espnow_diagnostics_t d = diag();
    assert(d.state == HC_ESPNOW_READY && d.radio_config_valid && d.init_heap_valid);
    assert(d.channel == 6 && d.bandwidth_mhz == 20 && d.power_save_disabled &&
           !strcmp(d.country_code, "DE") && d.registered_peers == 6 &&
           d.encrypted_peers == 6 && d.version == 2);
    assert(d.internal_before == 200000 && d.internal_after_init == 150000);
    assert(init_step == 30);
}
static void receive(uint8_t *src, uint8_t *dst, const uint8_t *data, int length, bool rssi)
{
    assert(retained_rx);
    wifi_pkt_rx_ctrl_t ctrl = {.rssi = -55};
    esp_now_recv_info_t info = {.src_addr = src, .des_addr = dst, .rx_ctrl = rssi ? &ctrl : NULL};
    retained_rx(&info, data, length);
}
static void stop(void)
{
    assert(hc_espnow_stop() == ESP_OK);
    assert(!wifi_initialized && !wifi_started && !now_initialized);
    assert(diag().cleanup_complete && diag().stop_heap_valid && !diag().radio_config_valid);
    assert(hc_espnow_start(pmk, peers, 6) == ESP_ERR_INVALID_STATE);
    unsigned n = notifications;
    uint8_t byte = 0;
    if (retained_rx) receive(peers[0].mac, local_mac, &byte, 1, true);
    if (retained_tx) complete(peers[0].mac, WIFI_IF_STA, ESP_NOW_SEND_SUCCESS);
    assert(notifications == n);
}
static void nominal(void)
{
    start();
    current_task = &other_token;
    hc_espnow_diagnostics_t d;
    hc_espnow_rx_t record;
    hc_espnow_completion_t c;
    uint8_t data[251] = {0};
    assert(!hc_espnow_get_diagnostics(&d) && !hc_espnow_receive(&record) &&
           !hc_espnow_take_completion(&c));
    assert(hc_espnow_send(peers[0].mac, data, 1) == ESP_ERR_INVALID_STATE &&
           hc_espnow_service() == ESP_ERR_INVALID_STATE && hc_espnow_stop() == ESP_ERR_INVALID_STATE);
    current_task = &owner_token;
    retained_rx(NULL, data, 1);
    receive(peers[0].mac, local_mac, NULL, 1, true);
    receive(NULL, local_mac, data, 1, true);
    receive(peers[0].mac, NULL, data, 1, true);
    receive(peers[0].mac, local_mac, data, 0, true);
    receive(peers[0].mac, local_mac, data, -1, true);
    receive(peers[0].mac, local_mac, data, 251, true);
    receive(unknown_mac, local_mac, data, 1, true);
    receive(peers[0].mac, broadcast, data, 1, true);
    receive(broadcast, local_mac, data, 1, true);
    for (unsigned i = 0; i < 9; ++i) {
        memset(data, (int)i, sizeof(data));
        ++clock_us;
        receive(peers[0].mac, local_mac, data, i ? 1 : 250, i != 1);
    }
    memset(data, 0xff, sizeof(data));
    d = diag();
    assert(d.rx_callbacks == 19 && d.rx_invalid == 7 && d.rx_rejected == 3 &&
           d.rx_enqueued == 8 && d.rx_drops == 1 && d.rx_occupancy == 8 &&
           d.rx_high_water == 8 && d.rx_time_valid && notifications == 8);
    for (unsigned i = 0; i < 8; ++i) {
        assert(hc_espnow_receive(&record));
        assert(record.length == (i ? 1 : 250) && record.data[0] == i);
        assert(record.rssi_valid == (i != 1));
        if (record.rssi_valid) assert(record.rssi_dbm == -55);
        assert(memcmp(record.source, peers[0].mac, 6) == 0 &&
               memcmp(record.destination, local_mac, 6) == 0);
        if (!i) assert(record.data[249] == 0);
    }
    assert(!hc_espnow_receive(&record) && diag().rx_occupancy == 0);
    assert(hc_espnow_send(NULL, data, 1) == ESP_ERR_INVALID_ARG);
    assert(hc_espnow_send(broadcast, data, 1) == ESP_ERR_INVALID_ARG);
    assert(hc_espnow_send(unknown_mac, data, 1) == ESP_ERR_INVALID_ARG);
    assert(hc_espnow_send(peers[0].mac, data, 0) == ESP_ERR_INVALID_ARG);
    assert(hc_espnow_send(peers[0].mac, data, 251) == ESP_ERR_INVALID_ARG);
    assert(sends == 0);
    assert(hc_espnow_send(peers[0].mac, data, 250) == ESP_OK);
    assert(hc_espnow_send(peers[0].mac, data, 1) == ESP_ERR_INVALID_STATE);
    assert(hc_espnow_stop() == ESP_ERR_INVALID_STATE);
    assert(!hc_espnow_take_completion(&c));
    clock_us += 42;
    complete(peers[0].mac, WIFI_IF_STA, ESP_NOW_SEND_SUCCESS);
    assert(hc_espnow_send(peers[0].mac, data, 1) == ESP_ERR_INVALID_STATE);
    assert(hc_espnow_take_completion(&c) && c.outcome == HC_ESPNOW_MAC_SUCCESS &&
           c.completed_us - c.submitted_us == 42);
    assert(!hc_espnow_take_completion(&c));
    assert(hc_espnow_send(peers[1].mac, data, 1) == ESP_OK);
    clock_us += 20;
    complete(peers[1].mac, WIFI_IF_STA, ESP_NOW_SEND_FAIL);
    assert(hc_espnow_take_completion(&c) && c.outcome == HC_ESPNOW_MAC_FAIL);
    early_callback = true;
    assert(hc_espnow_send(peers[0].mac, data, 1) == ESP_OK);
    assert(hc_espnow_take_completion(&c) && c.outcome == HC_ESPNOW_MAC_SUCCESS);
    early_callback = false;
    send_error = ESP_ERR_ESPNOW_NO_MEM;
    assert(hc_espnow_send(peers[0].mac, data, 1) == ESP_ERR_ESPNOW_NO_MEM);
    assert(!hc_espnow_take_completion(&c) && !diag().tx_locked);
    send_error = ESP_OK;
    assert(hc_espnow_send(peers[0].mac, data, 1) == ESP_OK);
    clock_us += HC_ESPNOW_TX_TIMEOUT_US - 1;
    assert(hc_espnow_service() == ESP_OK);
    ++clock_us;
    assert(hc_espnow_service() == ESP_ERR_TIMEOUT);
    d = diag();
    assert(d.state == HC_ESPNOW_FAILED && d.tx_locked && d.completion_pending &&
           !d.tx_in_flight && d.tx_submitted == 4 && d.tx_mac_success == 2 &&
           d.tx_mac_fail == 1 && d.tx_sdk_errors == 1 && d.tx_timeouts == 1 &&
           d.max_tx_latency_us == 42);
    complete(peers[0].mac, WIFI_IF_STA, ESP_NOW_SEND_SUCCESS);
    assert(hc_espnow_take_completion(&c) && c.outcome == HC_ESPNOW_TX_TIMEOUT);
    assert(!hc_espnow_take_completion(&c) && diag().tx_late_callbacks == 1);
    assert(hc_espnow_send(peers[0].mac, data, 1) == ESP_ERR_INVALID_STATE);
    stop();
}
static void invalid_credentials(unsigned which)
{
    size_t count = 6;
    uint8_t *key = pmk;
    hc_espnow_peer_t *list = peers;
    switch (which) {
    case 0: key = NULL; break;
    case 1: list = NULL; break;
    case 2: count = 0; break;
    case 3: count = 7; break;
    case 4: memset(pmk, 0, 16); break;
    case 5: memcpy(peers[1].mac, peers[0].mac, 6); break;
    case 6: memcpy(peers[1].lmk, peers[0].lmk, 16); break;
    case 7: memset(peers[0].lmk, 0, 16); break;
    case 8: memcpy(peers[0].lmk, pmk, 16); break;
    case 9: memcpy(peers[0].mac, broadcast, 6); break;
    case 10: memset(peers[0].mac, 0, 6); break;
    default: abort();
    }
    assert(hc_espnow_start(key, list, count) == ESP_ERR_INVALID_ARG);
    assert(init_step == 0 && diag().failed_stage == HC_ESPNOW_STAGE_CONFIG && diag().state == HC_ESPNOW_FAILED);
    stop();
}
static void fault(unsigned which)
{
    start();
    uint8_t data = 7;
    hc_espnow_completion_t c;
    if (which == 4) {
        send_error = ESP_ERR_ESPNOW_INTERNAL;
        assert(hc_espnow_send(peers[0].mac, &data, 1) == send_error);
        assert(!hc_espnow_take_completion(&c));
    } else {
        assert(hc_espnow_send(peers[0].mac, &data, 1) == ESP_OK);
        if (which == 0) complete(peers[1].mac, WIFI_IF_STA, ESP_NOW_SEND_SUCCESS);
        if (which == 1) complete(peers[0].mac, WIFI_IF_AP, ESP_NOW_SEND_SUCCESS);
        if (which == 2) { clock_us += HC_ESPNOW_TX_TIMEOUT_US; complete(peers[0].mac, WIFI_IF_STA, ESP_NOW_SEND_SUCCESS); }
        if (which == 3) retained_tx(NULL, ESP_NOW_SEND_SUCCESS);
        if (which == 5) {
            complete(peers[0].mac, WIFI_IF_STA, ESP_NOW_SEND_SUCCESS);
            assert(hc_espnow_take_completion(&c));
            complete(peers[0].mac, WIFI_IF_STA, ESP_NOW_SEND_SUCCESS);
            assert(!hc_espnow_take_completion(&c));
        } else {
            assert(hc_espnow_take_completion(&c));
            assert(c.outcome == (which == 2 ? HC_ESPNOW_TX_TIMEOUT : HC_ESPNOW_TX_UNCERTAIN));
        }
    }
    assert(diag().state == HC_ESPNOW_FAILED && diag().tx_locked);
    assert(hc_espnow_send(peers[0].mac, &data, 1) == ESP_ERR_INVALID_STATE);
    stop();
}

int main(int argc, char **argv)
{
    for (unsigned i = 0; i < 6; ++i) {
        peers[i].mac[0] = 2; peers[i].mac[5] = (uint8_t)(i + 2);
        peers[i].lmk[0] = (uint8_t)(i + 2);
    }
    assert(argc >= 2);
    const unsigned n = argc == 3 ? (unsigned)strtoul(argv[2], NULL, 10) : 0;
    if (!strcmp(argv[1], "nominal")) nominal();
    else if (!strcmp(argv[1], "credentials")) invalid_credentials(n);
    else if (!strcmp(argv[1], "init")) {
        fail_step = n;
        assert(hc_espnow_start(pmk, peers, 6) != ESP_OK);
        assert(init_step == n && diag().state == HC_ESPNOW_FAILED && diag().failed_stage != HC_ESPNOW_STAGE_NONE);
        stop();
    } else if (!strcmp(argv[1], "readback")) {
        bad_readback = n == 0; bad_peer_count = n == 1;
        if (n == 2) memcpy(peers[0].mac, local_mac, 6);
        assert(hc_espnow_start(pmk, peers, 6) != ESP_OK);
        assert(diag().state == HC_ESPNOW_FAILED); stop();
    } else if (!strcmp(argv[1], "fault")) fault(n);
    else if (!strcmp(argv[1], "cleanup")) {
        start(); cleanup_fail = n;
        assert(hc_espnow_stop() == MOCK_FAILURE && !diag().cleanup_complete);
        unsigned calls = cleanup_calls, wakes = notifications;
        uint8_t data = 0;
        receive(peers[0].mac, local_mac, &data, 1, true);
        complete(peers[0].mac, WIFI_IF_STA, ESP_NOW_SEND_SUCCESS);
        assert(notifications == wakes);
        assert(hc_espnow_stop() == MOCK_FAILURE && cleanup_calls == calls);
        assert(hc_espnow_start(pmk, peers, 6) == ESP_ERR_INVALID_STATE);
    } else abort();
    assert(lock_depth == 0);
    return 0;
}
