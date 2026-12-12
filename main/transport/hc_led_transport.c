#include "hc_led_transport.h"

#include <stdbool.h>
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *const TAG = "HC_SPI";

typedef enum {
    HC_DMA_FREE = 0,
    HC_DMA_ENCODING,
    HC_DMA_READY,
    HC_DMA_IN_FLIGHT,
    HC_DMA_QUARANTINED
} hc_dma_state_t;

typedef struct {
    uint8_t *data;
    spi_transaction_t transaction;
    hc_dma_state_t state;
} hc_dma_slot_t;

static hc_dma_slot_t s_slots[HC_LED_DMA_BUFFER_COUNT];
static TaskHandle_t s_owner;
static spi_device_handle_t s_device;
static bool s_attempted, s_bus, s_ready;

static bool is_owner(void)
{
    return s_owner != NULL && xTaskGetCurrentTaskHandle() == s_owner;
}

/* Never destroy a bus owned by another subsystem or release an uncertain
 * descriptor. On cleanup failure retain resources; recovery requires reboot.
 */
esp_err_t hc_led_transport_abort(void)
{
    if (!is_owner()) return ESP_ERR_INVALID_STATE;
    s_ready = false;
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        if (s_slots[i].state == HC_DMA_IN_FLIGHT || s_slots[i].state == HC_DMA_QUARANTINED) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    if (s_device != NULL) {
        esp_err_t err = spi_bus_remove_device(s_device);
        if (err != ESP_OK) return err;
        s_device = NULL;
    }
    if (s_bus) {
        esp_err_t err = spi_bus_free(HC_LED_SPI_HOST);
        if (err != ESP_OK) return err;
        s_bus = false;
    }
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        if (s_slots[i].data != NULL) heap_caps_free(s_slots[i].data);
        s_slots[i] = (hc_dma_slot_t){0};
    }
    return ESP_OK;
}

static esp_err_t init_failed(const char *stage, esp_err_t first)
{
    ESP_LOGE(TAG, "Init failed at %s: %s; TX prohibited", stage, esp_err_to_name(first));
    const esp_err_t cleanup = hc_led_transport_abort();
    if (cleanup != ESP_OK) {
        ESP_LOGE(TAG, "Cleanup failed: %s; resources retained, reboot required", esp_err_to_name(cleanup));
    }
    return first;
}

esp_err_t hc_led_transport_init(void)
{
    if (s_attempted || xPortGetCoreID() != 1) return ESP_ERR_INVALID_STATE;
    s_owner = xTaskGetCurrentTaskHandle();
    if (s_owner == NULL) return ESP_ERR_INVALID_STATE;
    s_attempted = true;
    const size_t heap_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t dma_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    const spi_bus_config_t bus = {
        .mosi_io_num = HC_LED_SPI_MOSI_GPIO, .miso_io_num = HC_LED_SPI_MISO_GPIO,
        .sclk_io_num = HC_LED_SPI_SCLK_GPIO, .quadwp_io_num = -1, .quadhd_io_num = -1,
        .data4_io_num = -1, .data5_io_num = -1, .data6_io_num = -1, .data7_io_num = -1,
        .data_io_default_level = false,
        .max_transfer_sz = HC_LED_SPI_MAX_TRANSFER_BYTES,
        .isr_cpu_id = HC_LED_SPI_ISR_CPU,
    };
    const spi_device_interface_config_t device = {
        .clock_source = SPI_CLK_SRC_APB,
        .clock_speed_hz = HC_LED_SPI_CLOCK_HZ,
        .mode = HC_LED_SPI_MODE, .spics_io_num = HC_LED_SPI_CS_GPIO,
        .flags = HC_LED_SPI_DEVICE_FLAGS, .queue_size = HC_LED_SPI_TRANSACTION_QUEUE_DEPTH,
    };
    esp_err_t err = spi_bus_initialize(HC_LED_SPI_HOST, &bus, HC_LED_SPI_DMA_CHANNEL);
    if (err != ESP_OK) return init_failed("bus", err);
    s_bus = true;
    err = spi_bus_add_device(HC_LED_SPI_HOST, &device, &s_device);
    if (err != ESP_OK) return init_failed("device", err);
    if (s_device == NULL) return init_failed("device handle", ESP_ERR_INVALID_STATE);
    size_t max_bytes = 0;
    err = spi_bus_get_max_transaction_len(HC_LED_SPI_HOST, &max_bytes);
    if (err != ESP_OK) return init_failed("max transaction query", err);
    if (max_bytes < HC_LED_DMA_BUFFER_BYTES) return init_failed("max transaction size", ESP_ERR_INVALID_SIZE);
    int actual_khz = 0;
    err = spi_device_get_actual_freq(s_device, &actual_khz);
    if (err != ESP_OK) return init_failed("clock query", err);
    if (actual_khz <= 0) return init_failed("clock result", ESP_ERR_INVALID_STATE);
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        hc_dma_slot_t *slot = &s_slots[i];
        slot->data = spi_bus_dma_memory_alloc(HC_LED_SPI_HOST, HC_LED_DMA_BUFFER_BYTES,
                                              MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (slot->data == NULL) return init_failed("DMA allocation", ESP_ERR_NO_MEM);
        if (!esp_ptr_internal(slot->data) || !esp_ptr_dma_capable(slot->data) ||
            (uintptr_t)slot->data % 4U != 0U) {
            return init_failed("DMA capabilities/alignment", ESP_ERR_INVALID_STATE);
        }
        err = hc_led_encoder_init_padding(slot->data, HC_LED_DMA_BUFFER_BYTES);
        if (err != ESP_OK) return init_failed("reset padding", err);
        slot->transaction = (spi_transaction_t){
            .flags = SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL,
            .length = HC_LED_DMA_BUFFER_BYTES * CHAR_BIT,
            .tx_buffer = slot->data,
        };
        slot->state = HC_DMA_FREE;
    }
    s_ready = true;
    ESP_LOGI(TAG, "SPI2 MOSI=%d mode=%u requested=%lu Hz driver=%d kHz max=%zu B; DMA=%u x %zu B, alignment >=4 B; TX prohibited",
             HC_LED_SPI_MOSI_GPIO, (unsigned)HC_LED_SPI_MODE, (unsigned long)HC_LED_SPI_CLOCK_HZ,
             actual_khz, max_bytes, (unsigned)HC_LED_DMA_BUFFER_COUNT, (size_t)HC_LED_DMA_BUFFER_BYTES);
    ESP_LOGI(TAG, "INIT internal free before=%zu after=%zu B; DMA before=%zu after=%zu B (overlapping heaps)",
             heap_before, heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             dma_before, heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    return ESP_OK;
}

esp_err_t hc_led_transport_prepare(const hc_led_frame_t *frame, uint8_t brightness,
                                   size_t *out_slot)
{
    if (frame == NULL || out_slot == NULL) return ESP_ERR_INVALID_ARG;
    if (!is_owner() || !s_ready) return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        hc_dma_slot_t *slot = &s_slots[i];
        if (slot->state != HC_DMA_FREE) continue;
        slot->state = HC_DMA_ENCODING;
        const esp_err_t err = hc_led_encoder_encode(frame, brightness, slot->data, HC_LED_DMA_BUFFER_BYTES);
        slot->state = err == ESP_OK ? HC_DMA_READY : HC_DMA_FREE;
        if (err == ESP_OK) *out_slot = i;
        return err;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t hc_led_transport_discard(size_t slot)
{
    if (slot >= HC_LED_DMA_BUFFER_COUNT) return ESP_ERR_INVALID_ARG;
    if (!is_owner() || !s_ready || s_slots[slot].state != HC_DMA_READY) return ESP_ERR_INVALID_STATE;
    s_slots[slot].state = HC_DMA_FREE;
    return ESP_OK;
}
