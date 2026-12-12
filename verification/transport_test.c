#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "freertos/task.h"
#include "hc_led_transport.h"
#include "hc_led_render.h"

static int scenario, core = 1, owner_token, other_token, device_token;
static TaskHandle_t owner = &owner_token;
static bool bus, device;
static unsigned calls, allocated, freed;
static void *raw[HC_LED_DMA_BUFFER_COUNT], *visible[HC_LED_DMA_BUFFER_COUNT];

int xPortGetCoreID(void) { return core; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return owner; }
const char *esp_err_to_name(esp_err_t err) { (void)err; return "mock"; }
void mock_log(const char *tag, const char *fmt, ...) { (void)tag; (void)fmt; }
size_t heap_caps_get_free_size(uint32_t caps) { (void)caps; return 300000U - (allocated-freed)*HC_LED_DMA_BUFFER_BYTES; }

esp_err_t spi_bus_initialize(int host, const spi_bus_config_t *cfg, int dma)
{
    assert(!bus && host == SPI2_HOST && dma == SPI_DMA_CH_AUTO);
    assert(cfg->mosi_io_num == 19 && cfg->miso_io_num == -1 && cfg->sclk_io_num == -1);
    assert(cfg->quadwp_io_num == -1 && cfg->quadhd_io_num == -1);
    assert(cfg->data4_io_num == -1 && cfg->data5_io_num == -1 && cfg->data6_io_num == -1 && cfg->data7_io_num == -1);
    assert(!cfg->data_io_default_level && cfg->max_transfer_sz == 10784 && cfg->isr_cpu_id == ESP_INTR_CPU_AFFINITY_1);
    if (scenario == 1) return ESP_FAIL;
    bus = true;
    return ESP_OK;
}
esp_err_t spi_bus_add_device(int host, const spi_device_interface_config_t *cfg, spi_device_handle_t *out)
{
    assert(bus && !device && host == SPI2_HOST);
    assert(cfg->clock_source == SPI_CLK_SRC_APB && cfg->clock_speed_hz == 3200000 && cfg->spics_io_num == -1);
    assert(cfg->mode == 0 && cfg->flags == 0 && cfg->queue_size == 1);
    assert(!cfg->command_bits && !cfg->address_bits && !cfg->dummy_bits);
    if (scenario == 2) return ESP_FAIL;
    device = true;
    *out = &device_token;
    return ESP_OK;
}
esp_err_t spi_bus_get_max_transaction_len(int host, size_t *out)
{
    assert(bus && device && host == SPI2_HOST); /* IDF master context requires a device. */
    if (scenario == 3) return ESP_FAIL;
    *out = scenario == 4 ? 10783 : 12276;
    return ESP_OK;
}
esp_err_t spi_device_get_actual_freq(spi_device_handle_t handle, int *out)
{
    assert(bus && device && handle == &device_token);
    if (scenario == 5) return ESP_FAIL;
    *out = scenario == 6 ? 0 : 3200;
    return ESP_OK;
}
esp_err_t spi_bus_remove_device(spi_device_handle_t handle)
{
    assert(bus && device && handle == &device_token);
    if (scenario == 12) return ESP_FAIL;
    device = false;
    return ESP_OK;
}
esp_err_t spi_bus_free(int host)
{
    assert(bus && !device && host == SPI2_HOST);
    if (scenario == 13) return ESP_FAIL;
    bus = false;
    return ESP_OK;
}
void *spi_bus_dma_memory_alloc(int host, size_t size, uint32_t caps)
{
    assert(bus && device && host == SPI2_HOST && size == 10784);
    assert(caps == (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    ++calls;
    if ((scenario == 7 && calls == 1) || (scenario == 8 && calls == HC_LED_DMA_BUFFER_COUNT)) return NULL;
    assert(allocated < HC_LED_DMA_BUFFER_COUNT);
    raw[allocated] = aligned_alloc(16U, size + 16U);
    assert(raw[allocated]);
    visible[allocated] = (uint8_t *)raw[allocated] + (scenario == 11 ? 1U : 0U);
    memset(visible[allocated], 0xA5, size);
    return visible[allocated++];
}
static bool known(const void *p)
{
    for (unsigned i = 0; i < allocated; ++i) if (visible[i] == p && raw[i]) return true;
    return false;
}
bool esp_ptr_internal(const void *p)
{
    return known(p) && scenario != 9 && !((scenario == 12 || scenario == 13) && calls == HC_LED_DMA_BUFFER_COUNT);
}
bool esp_ptr_dma_capable(const void *p) { return known(p) && scenario != 10; }
void heap_caps_free(void *p)
{
    assert(!bus && !device);
    for (unsigned i = 0; i < allocated; ++i) {
        if (visible[i] == p && raw[i]) {
            free(raw[i]); raw[i] = NULL; ++freed; return;
        }
    }
    assert(false);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    scenario = atoi(argv[1]);
    assert(scenario >= 0 && scenario < 15);
    if (scenario == 14) {
        core = 0;
        assert(hc_led_transport_init() == ESP_ERR_INVALID_STATE);
        core = 1; owner = NULL;
        assert(hc_led_transport_init() == ESP_ERR_INVALID_STATE);
        owner = &owner_token;
    }
    const esp_err_t result = hc_led_render_prepare();
    if (scenario == 0 || scenario == 14) {
        assert(result == ESP_OK && bus && device && allocated == HC_LED_DMA_BUFFER_COUNT);
        for (unsigned i = 0; i < allocated; ++i) {
            const uint8_t *p = visible[i];
            for (size_t j = 0; j < HC_LED_ENCODED_DATA_BYTES; ++j) assert(p[j] == 0x88);
            for (size_t j = HC_LED_ENCODED_DATA_BYTES; j < HC_LED_DMA_BUFFER_BYTES; ++j) assert(p[j] == 0);
        }
        hc_led_frame_t frame = {0};
        size_t slot = SIZE_MAX;
        assert(hc_led_transport_prepare(NULL, 255, &slot) == ESP_ERR_INVALID_ARG);
        assert(hc_led_transport_prepare(&frame, 255, NULL) == ESP_ERR_INVALID_ARG);
        assert(hc_led_transport_discard(HC_LED_DMA_BUFFER_COUNT) == ESP_ERR_INVALID_ARG);
        assert(hc_led_transport_discard(0) == ESP_ERR_INVALID_STATE);
        owner = &other_token;
        assert(hc_led_transport_prepare(&frame, 255, &slot) == ESP_ERR_INVALID_STATE);
        assert(hc_led_transport_discard(0) == ESP_ERR_INVALID_STATE);
        assert(hc_led_transport_abort() == ESP_ERR_INVALID_STATE);
        owner = &owner_token;
        for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
            assert(hc_led_transport_prepare(&frame, 255, &slot) == ESP_OK && slot == i);
        }
        slot = SIZE_MAX;
        assert(hc_led_transport_prepare(&frame, 255, &slot) == ESP_ERR_NOT_FOUND && slot == SIZE_MAX);
        assert(hc_led_transport_discard(0) == ESP_OK);
        assert(hc_led_transport_discard(0) == ESP_ERR_INVALID_STATE);
        assert(hc_led_transport_prepare(&frame, 255, &slot) == ESP_OK && slot == 0);
        assert(calls == HC_LED_DMA_BUFFER_COUNT);
        assert(hc_led_transport_abort() == ESP_OK);
        assert(!device && !bus && allocated == freed);
        assert(hc_led_transport_prepare(&frame, 255, &slot) == ESP_ERR_INVALID_STATE);
    } else {
        assert(result != ESP_OK);
        if (scenario == 12 || scenario == 13) {
            assert(bus && device == (scenario == 12) && allocated == HC_LED_DMA_BUFFER_COUNT && freed == 0);
            /* Simulated reboot frees the retained host-only allocations. */
            for (unsigned i = 0; i < allocated; ++i) free(raw[i]);
        } else {
            assert(!bus && !device && allocated == freed);
        }
    }
    assert(hc_led_transport_init() == ESP_ERR_INVALID_STATE);
    printf("PASS count=%u scenario=%d\n", (unsigned)HC_LED_DMA_BUFFER_COUNT, scenario);
    return 0;
}
