/* Verification-only stimulus/response logger. No command, UI or recovery
 * path. The lamp, not this disposable client, is the qualification target. */
#include <inttypes.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hc_enp_session.h"

static const char *TAG = "TEST_PEER";
static hc_provisioning_t config;
static hc_enp_session_t session;

static void retain_owner(void)
{
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}

static bool wait_idle_until(int64_t deadline)
{
    do {
        if (hc_espnow_service() != ESP_OK) return false;
        hc_espnow_rx_t rx;
        for (unsigned i = 0; i < 8 && hc_espnow_receive(&rx); ++i) {}
        vTaskDelay(pdMS_TO_TICKS(10));
    } while (esp_timer_get_time() < deadline);
    return true;
}

static bool probe(unsigned number, bool *transport_ok)
{
    const hc_logical_peer_t *lamp = &config.logical[0];
    const uint8_t *mac = config.physical[lamp->physical_index].mac;
    uint8_t body[HC_HELLO_BODY_SIZE] = {ENP_HELLO_INIT};
    if (!hc_enp_random_nonzero(body + 1, ENP_TOKEN_SIZE) ||
        !enp_write_uint(body, sizeof(body), 33, 2, ENP_STANDARD_MAX) ||
        !enp_write_uint(body, sizeof(body), 35, 2, ENP_STANDARD_MAX)) return false;
    const enp_header_t header = {
        .major = ENP_MAJOR, .minor = ENP_MINOR, .type = ENP_HELLO,
        .source_id = config.device_id, .destination_id = lamp->id,
        .source_boot = session.boot_id
    };
    uint8_t packet[ENP_STANDARD_MAX];
    size_t written;
    if (enp_auth_encode(&session.auth, lamp->key, &header, body, sizeof(body),
                        packet, sizeof(packet), &written) != ENP_OK) return false;

    const int64_t first = esp_timer_get_time();
    for (unsigned attempt = 1; attempt <= HC_HELLO_MAX_REPLIES; ++attempt) {
        const int64_t start = esp_timer_get_time();
        const esp_err_t sent = hc_espnow_send(mac, packet, written);
        ESP_LOGI(TAG, "t=%" PRId64 " probe=%u attempt=%u HELLO INIT bytes=%u submit=%d",
                 start, number, attempt, (unsigned)written, (int)sent);
        if (sent != ESP_OK) {
            if (sent != ESP_ERR_NO_MEM) { *transport_ok = false; return false; }
            if (!wait_idle_until(start + (int64_t)HC_HELLO_STAGE_US)) {
                *transport_ok = false;
                return false;
            }
            continue;
        }
        bool tx_done = false, challenge = false;
        for (;;) {
            const esp_err_t status = hc_espnow_service();
            hc_espnow_completion_t completion;
            if (hc_espnow_take_completion(&completion)) {
                tx_done = true;
                ESP_LOGI(TAG, "probe=%u MAC outcome=%d callback t=%" PRIu64,
                         number, (int)completion.outcome, completion.completed_us);
            }
            if (status != ESP_OK) {
                ESP_LOGE(TAG, "Transport failed=%d", (int)status);
                *transport_ok = false;
                return false;
            }
            hc_espnow_rx_t rx;
            for (unsigned i = 0; i < 8 && hc_espnow_receive(&rx); ++i) {
                enp_packet_view_t view;
                if (memcmp(rx.source, mac, 6) || memcmp(rx.destination, config.mac, 6) ||
                    enp_auth_decode(&session.auth, lamp->key, lamp->id, config.device_id,
                                    rx.data, rx.length, &view) != ENP_OK ||
                    view.header.type != ENP_HELLO || view.body[0] != ENP_HELLO_CHALLENGE ||
                    view.header.destination_boot != session.boot_id ||
                    memcmp(view.body + 1, body + 1, ENP_TOKEN_SIZE)) {
                    ESP_LOGW(TAG, "probe=%u RX rejected/ignored", number);
                    continue;
                }
                if (!challenge) {
                    const uint64_t elapsed = rx.received_us >= (uint64_t)first ?
                        rx.received_us - (uint64_t)first : 0;
                    ESP_LOGI(TAG, "t=%" PRIu64 " probe=%u CHALLENGE authenticated"
                             " source=%" PRIu64 " boot=%" PRIu64 " elapsed_us=%" PRIu64
                             " RSSI_valid=%d RSSI=%d; no session installed",
                             rx.received_us, number, view.header.source_id,
                             view.header.source_boot, elapsed, rx.rssi_valid, rx.rssi_dbm);
                    challenge = true;
                }
            }
            if (tx_done && challenge) return true;
            if (tx_done && esp_timer_get_time() - start >= (int64_t)HC_HELLO_STAGE_US)
                break;
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    return false;
}

void app_main(void)
{
    uint8_t mac[6];
    if (hc_provisioning_read_mac(mac) == ESP_OK)
        ESP_LOGI(TAG, "STA MAC=%02x:%02x:%02x:%02x:%02x:%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    const esp_err_t loaded = hc_provisioning_load(&config);
    if (loaded != ESP_OK || config.device_type != 2 || config.role != HC_ROLE_CONTROLLER ||
        config.physical_count != 1 || config.logical_count != 1) {
        ESP_LOGW(TAG, "Need valid XIAO controller configuration with exactly one lamp peer; status=%d", (int)loaded);
        hc_provisioning_clear(&config);
        return;
    }
    const esp_err_t started = hc_espnow_start(config.pmk, config.physical, config.physical_count);
    hc_provisioning_clear_radio_keys(&config);
    hc_espnow_diagnostics_t radio;
    if (started != ESP_OK) {
        ESP_LOGE(TAG, "Radio init failed=%d", (int)started);
        hc_provisioning_clear(&config);
        if (!hc_espnow_get_diagnostics(&radio) || !radio.cleanup_complete) retain_owner();
        return;
    }
    bool transport_ok = hc_espnow_get_diagnostics(&radio) && !memcmp(radio.mac, config.mac, 6)
        && hc_enp_session_init(&session);
    unsigned passed = 0, attempted = 0;
    /* Six human-observable, independent HELLO exchanges spaced ten seconds
     * apart. No CONFIRM, fake catalogue, state mutation or command producer. */
    for (unsigned i = 1; i <= 6 && transport_ok; ++i) {
        const int64_t next = esp_timer_get_time() + INT64_C(10000000);
        ++attempted;
        const bool ok = probe(i, &transport_ok);
        passed += ok;
        ESP_LOGI(TAG, "probe=%u %s", i, ok ? "AUTHENTICATED_RESPONSE" : "NO_VALID_RESPONSE");
        if (transport_ok) transport_ok = wait_idle_until(next);
    }
    ESP_LOGI(TAG, "HELLO probe result %u/%u; transport_ok=%d; no ENP session or commands",
             passed, attempted, transport_ok);
    hc_enp_session_deinit(&session);
    hc_provisioning_clear(&config);
    for (unsigned i = 0; i < 5; ++i) {
        const esp_err_t err = hc_espnow_stop();
        if (err == ESP_OK) return;
        if (err != ESP_ERR_INVALID_STATE) break;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGE(TAG, "Cleanup not confirmed; retaining transport owner until reset");
    retain_owner();
}
