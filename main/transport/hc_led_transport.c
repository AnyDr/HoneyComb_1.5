#include "hc_led_transport.h"

#include <stdbool.h>
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hc_emergency.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *const TAG = "HC_SPI";

typedef enum {
    HC_DMA_FREE = 0,
    HC_DMA_ENCODING,
    HC_DMA_READY,
    HC_DMA_RESERVED,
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
static bool s_faulted;
static size_t s_outstanding = HC_LED_DMA_BUFFER_COUNT;
static int64_t s_submitted_us;
static hc_render_fault_reason_t s_last_fault;
static esp_err_t s_last_error;
static uint32_t s_driver_khz, s_max_transfer;
static uint64_t s_encode_errors, s_tx_errors, s_timeouts;

static void increment(uint64_t *counter)
{
    if (*counter != UINT64_MAX) ++*counter;
}

/* Same-core ISR, wake hint only. The driver enqueues its result after this
 * callback; the returned descriptor, not this notification, releases DMA. */
static void tx_done_isr(spi_transaction_t *transaction)
{
    (void)transaction;
    BaseType_t woken = pdFALSE;
    xTaskNotifyIndexedFromISR(s_owner, HC_NOTIFY_INDEX, HC_NOTIFY_RENDER_TX_DONE,
                              eSetBits, &woken);
    if (woken == pdTRUE) portYIELD_FROM_ISR();
}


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
    if (s_outstanding != HC_LED_DMA_BUFFER_COUNT) return ESP_ERR_INVALID_STATE;
    s_ready = false;
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        if (s_slots[i].state == HC_DMA_RESERVED || s_slots[i].state == HC_DMA_IN_FLIGHT ||
            s_slots[i].state == HC_DMA_QUARANTINED) {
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
        .post_cb = tx_done_isr,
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
    s_driver_khz = (uint32_t)actual_khz;
    s_max_transfer = (uint32_t)max_bytes;
    s_ready = true;
    ESP_LOGI(TAG, "SPI2 MOSI=%d mode=%u requested=%lu Hz driver=%d kHz max=%zu B; DMA=%u x %zu B, alignment >=4 B; TX prohibited",
             HC_LED_SPI_MOSI_GPIO, (unsigned)HC_LED_SPI_MODE, (unsigned long)HC_LED_SPI_CLOCK_HZ,
             actual_khz, max_bytes, (unsigned)HC_LED_DMA_BUFFER_COUNT, (size_t)HC_LED_DMA_BUFFER_BYTES);
    ESP_LOGI(TAG, "INIT internal free before=%zu after=%zu B; DMA before=%zu after=%zu B (overlapping heaps)",
             heap_before, heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             dma_before, heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    return ESP_OK;
}

static void discard_ready(void)
{
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        if (s_slots[i].state == HC_DMA_READY) s_slots[i].state = HC_DMA_FREE;
    }
}

static void fault(hc_render_fault_reason_t reason, esp_err_t err)
{
    s_faulted = true;
    discard_ready();
    /* Suppress repeated identical polling errors while quarantined. First
     * and last distinct faults remain available independently of logging. */
    if (reason == s_last_fault && err == s_last_error) return;
    if (reason == HC_RENDER_FAULT_ENCODE) increment(&s_encode_errors);
    else if (reason == HC_RENDER_FAULT_TIMEOUT) increment(&s_timeouts);
    else increment(&s_tx_errors);
    s_last_fault = reason;
    s_last_error = err;
    (void)hc_render_fault_publish(reason, err);
    ESP_LOGE(TAG, "Transport fault reason=%d error=%s; TX inhibited until reboot",
             (int)reason, esp_err_to_name(err));
}

esp_err_t hc_led_transport_prepare(const hc_led_frame_t *frame, uint8_t brightness,
                                   size_t *out_slot)
{
    if (frame == NULL || out_slot == NULL) return ESP_ERR_INVALID_ARG;
    if (!is_owner() || !s_ready || s_faulted) return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        hc_dma_slot_t *slot = &s_slots[i];
        if (slot->state != HC_DMA_FREE) continue;
        slot->state = HC_DMA_ENCODING;
        const esp_err_t err = hc_led_encoder_encode(frame, brightness, slot->data, HC_LED_DMA_BUFFER_BYTES);
        slot->state = err == ESP_OK ? HC_DMA_READY : HC_DMA_FREE;
        if (err == ESP_OK) *out_slot = i;
        else fault(HC_RENDER_FAULT_ENCODE, err);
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

void hc_led_transport_observe_permission(void)
{
    if (is_owner() && !hc_tx_admission_allowed()) discard_ready();
}

bool hc_led_transport_has_outstanding(void)
{
    return is_owner() && s_outstanding != HC_LED_DMA_BUFFER_COUNT;
}

/* ESP-IDF 5.5.1: validation/setup and queue-full failures precede enqueue;
 * spi_bus_lock_bg_request() returns ESP_OK in the pinned implementation.
 * Unknown errors are conservatively treated as uncertain ownership. */
static bool definite_rejection(esp_err_t err)
{
    return err == ESP_ERR_INVALID_ARG || err == ESP_ERR_INVALID_STATE ||
           err == ESP_ERR_NO_MEM || err == ESP_ERR_TIMEOUT;
}

static bool release_slot(void)
{
    s_slots[s_outstanding].state = HC_DMA_FREE;
    s_outstanding = HC_LED_DMA_BUFFER_COUNT;
    if (!hc_tx_admission_release()) {
        fault(HC_RENDER_FAULT_ADMISSION, ESP_ERR_INVALID_STATE);
        return false;
    }
    return true;
}

esp_err_t hc_led_transport_submit(size_t slot)
{
    if (slot >= HC_LED_DMA_BUFFER_COUNT) return ESP_ERR_INVALID_ARG;
    if (!is_owner() || !s_ready || s_faulted || s_outstanding != HC_LED_DMA_BUFFER_COUNT ||
        s_slots[slot].state != HC_DMA_READY) return ESP_ERR_INVALID_STATE;
    if (!hc_tx_admission_reserve()) {
        discard_ready();
        return ESP_ERR_INVALID_STATE;
    }
    /* Shared reservation is authoritative; only this task accesses the slot.
     * A revoke after this admission can still race with the SDK submission. */
    s_outstanding = slot;
    s_slots[slot].state = HC_DMA_RESERVED;
    if (!hc_tx_admission_allowed()) {
        (void)release_slot();
        discard_ready();
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = spi_device_queue_trans(s_device, &s_slots[slot].transaction, 0);
    if (err == ESP_OK) {
        s_submitted_us = esp_timer_get_time();
        s_slots[slot].state = HC_DMA_IN_FLIGHT;
    } else {
        if (definite_rejection(err)) (void)release_slot();
        else s_slots[slot].state = HC_DMA_QUARANTINED;
        fault(HC_RENDER_FAULT_SUBMISSION, err);
    }
    return err;
}

esp_err_t hc_led_transport_service(hc_led_tx_result_t *result)
{
    if (result == NULL) return ESP_ERR_INVALID_ARG;
    if (!is_owner() || !s_ready) return ESP_ERR_INVALID_STATE;
    *result = (hc_led_tx_result_t){0};
    if (s_outstanding == HC_LED_DMA_BUFFER_COUNT) return ESP_OK;
    hc_dma_slot_t *slot = &s_slots[s_outstanding];
    esp_err_t service_error = ESP_OK;
    if (slot->state == HC_DMA_IN_FLIGHT) {
        const int64_t now = esp_timer_get_time();
        if (now < s_submitted_us || now - s_submitted_us >= HC_LED_TX_TIMEOUT_US) {
            slot->state = HC_DMA_QUARANTINED;
            service_error = ESP_ERR_TIMEOUT;
            fault(HC_RENDER_FAULT_TIMEOUT, service_error);
        }
    }
    spi_transaction_t *returned = NULL;
    const esp_err_t err = spi_device_get_trans_result(s_device, &returned, 0);
    if (err == ESP_ERR_TIMEOUT) return service_error;
    if (err != ESP_OK || returned != &slot->transaction) {
        slot->state = HC_DMA_QUARANTINED;
        fault(err == ESP_OK ? HC_RENDER_FAULT_DESCRIPTOR : HC_RENDER_FAULT_RESULT,
              err == ESP_OK ? ESP_ERR_INVALID_STATE : err);
        return err == ESP_OK ? ESP_ERR_INVALID_STATE : err;
    }
    result->returned = true;
    result->successful = slot->state == HC_DMA_IN_FLIGHT && !s_faulted;
    result->slot = s_outstanding;
    if (!release_slot()) {
        result->successful = false;
        return ESP_ERR_INVALID_STATE;
    }
    return service_error;
}

bool hc_led_transport_get_info(hc_led_transport_info_t *info)
{
    if (!is_owner() || !info) return false;
    *info = (hc_led_transport_info_t){.ready = s_ready, .faulted = s_faulted,
        .driver_khz = s_driver_khz, .max_transfer_bytes = s_max_transfer,
        .encode_errors = s_encode_errors, .tx_errors = s_tx_errors, .timeouts = s_timeouts};
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        if (s_slots[i].state == HC_DMA_FREE) ++info->free_count;
        if (s_slots[i].state == HC_DMA_READY) ++info->ready_count;
        if (s_slots[i].state == HC_DMA_QUARANTINED) ++info->quarantine_count;
    }
    if (s_outstanding != HC_LED_DMA_BUFFER_COUNT) {
        info->outstanding_count = 1U;
        if (s_slots[s_outstanding].state == HC_DMA_IN_FLIGHT)
            info->deadline_us = s_submitted_us > INT64_MAX - HC_LED_TX_TIMEOUT_US ?
                INT64_MAX : s_submitted_us + HC_LED_TX_TIMEOUT_US;
    }
    return true;
}
