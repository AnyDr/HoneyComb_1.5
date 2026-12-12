#include "hc_led_render.h"
#include "hc_led_transport.h"
#include "esp_log.h"

static const char *const TAG = "HC_RENDER";
static hc_led_frame_t s_frame;

void hc_led_render_abort(void)
{
    const esp_err_t err = hc_led_transport_abort();
    if (err != ESP_OK) ESP_LOGE(TAG, "Abort cleanup failed: %s; reboot required", esp_err_to_name(err));
}

esp_err_t hc_led_render_prepare(void)
{
    esp_err_t err = hc_led_transport_init();
    if (err != ESP_OK) return err;
    err = hc_led_frame_clear(&s_frame);
    if (err != ESP_OK) goto failed;
    /* Hold every prepared slot until all are exercised, then release them.
     * This proves the configured buffer count without issuing a transaction.
     */
    size_t slots[HC_LED_DMA_BUFFER_COUNT];
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        err = hc_led_transport_prepare(&s_frame, 255U, &slots[i]);
        if (err != ESP_OK) goto failed;
    }
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        err = hc_led_transport_discard(slots[i]);
        if (err != ESP_OK) goto failed;
    }
    ESP_LOGI(TAG, "Framebuffer=%zu B; %u RAM black frames prepared/discarded; all slots FREE; no TX",
             sizeof(s_frame), (unsigned)HC_LED_DMA_BUFFER_COUNT);
    return ESP_OK;
failed:
    ESP_LOGE(TAG, "RAM frame preparation failed: %s", esp_err_to_name(err));
    hc_led_render_abort();
    return err;
}

bool hc_led_render_service(void)
{
    hc_led_transport_observe_permission();
    hc_led_tx_result_t result;
    (void)hc_led_transport_service(&result);
    return hc_led_transport_has_outstanding();
}
