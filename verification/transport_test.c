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
/* Include the actual arbiter in this host translation unit to inject permission
 * privately. Production firmware has no grant API or test-enabled build flag. */
#include "hc_emergency.c"

static int scenario, core = 1, owner_token, other_token, device_token;
static TaskHandle_t owner = &owner_token;
static bool bus, device;
static int control_token, safety_token, lock_depth;
static int64_t now_us = 1000;
static unsigned queue_calls, result_calls;
static uint32_t render_notifications, control_notifications, safety_notifications;
static void (*post_cb)(spi_transaction_t *);
static spi_transaction_t *pending, wrong_descriptor;
static bool result_ready, wrong_result, result_error, inject_at_reservation;
static void revoke_fixture(void);
static void emergency_fixture(void);

void mock_enter(portMUX_TYPE *lock) { assert(*lock == 0 && lock_depth == 0); *lock = 1; ++lock_depth; }
void mock_exit(portMUX_TYPE *lock)
{
    assert(*lock == 1 && lock_depth == 1);
    *lock = 0;
    --lock_depth;
    if (inject_at_reservation && s_tx_reserved) {
        inject_at_reservation = false;
        if (scenario == 34) revoke_fixture();
        else emergency_fixture();
    }
}
int64_t esp_timer_get_time(void) { assert(lock_depth == 0); return now_us; }
TaskHandle_t hc_tasks_get_notification_handle(hc_task_id_t id)
{
    assert(lock_depth == 0);
    if (id == HC_TASK_RENDER) return &owner_token;
    if (id == HC_TASK_CONTROL) return &control_token;
    if (id == HC_TASK_SAFETY) return &safety_token;
    return NULL;
}
BaseType_t xTaskNotifyIndexed(TaskHandle_t task, UBaseType_t index, uint32_t bits, eNotifyAction action)
{
    assert(lock_depth == 0 && index == HC_NOTIFY_INDEX && action == eSetBits);
    if (task == &owner_token) render_notifications |= bits;
    else if (task == &control_token) control_notifications |= bits;
    else if (task == &safety_token) safety_notifications |= bits;
    else assert(false);
    return pdTRUE;
}
BaseType_t xTaskNotifyIndexedFromISR(TaskHandle_t task, UBaseType_t index, uint32_t bits,
                                    eNotifyAction action, BaseType_t *woken)
{
    *woken = pdTRUE;
    return xTaskNotifyIndexed(task, index, bits, action);
}
bool hc_snapshots_publish_safety(const hc_safety_snapshot_t *snapshot)
{
    assert(lock_depth == 0 && snapshot->emergency_latched);
    assert(control_notifications & HC_NOTIFY_CONTROL_EMERGENCY);
    assert(render_notifications & HC_NOTIFY_RENDER_REVOKE);
    return true;
}
static void grant_fixture(void)
{
    portENTER_CRITICAL(&s_emergency_lock);
    s_tx_permission = true;
    portEXIT_CRITICAL(&s_emergency_lock);
}
static void revoke_fixture(void)
{
    owner = &control_token;
    assert(hc_tx_admission_revoke());
    owner = &owner_token;
}
static void emergency_fixture(void)
{
    owner = &safety_token;
    assert(hc_emergency_publish(HC_EMERGENCY_UNIMPLEMENTED));
    owner = &owner_token;
}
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
    assert(cfg->post_cb != NULL);
    post_cb = cfg->post_cb;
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

esp_err_t spi_device_queue_trans(spi_device_handle_t handle, spi_transaction_t *trans, TickType_t wait)
{
    assert(lock_depth == 0 && handle == &device_token && wait == 0 && !pending);
    assert(s_tx_reserved);
    assert(trans->length == 86272 && trans->flags == SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL);
    assert(trans->rx_buffer == NULL && trans->rxlength == 0 && known(trans->tx_buffer));
    ++queue_calls;
    if (scenario == 19) return ESP_ERR_TIMEOUT;
    if (scenario == 20) return ESP_ERR_INVALID_ARG;
    if (scenario == 21) return ESP_ERR_NO_MEM;
    if (scenario == 22) return ESP_ERR_INVALID_STATE;
    if (scenario == 26) revoke_fixture(); /* Already admitted, not a new admission. */
    if (scenario == 27) emergency_fixture();
    pending = trans;
    if (scenario == 23) return ESP_FAIL; /* Unknown: the driver may own it. */
    return ESP_OK;
}
esp_err_t spi_device_get_trans_result(spi_device_handle_t handle, spi_transaction_t **trans, TickType_t wait)
{
    assert(lock_depth == 0 && handle == &device_token && wait == 0);
    ++result_calls;
    if (result_error) return ESP_FAIL;
    if (wrong_result) { wrong_result = false; *trans = &wrong_descriptor; return ESP_OK; }
    if (!result_ready || !pending) return ESP_ERR_TIMEOUT;
    *trans = pending;
    pending = NULL;
    result_ready = false;
    return ESP_OK;
}
static void finish_dma(void)
{
    assert(pending && post_cb);
    post_cb(pending); /* SDK callback precedes its return-queue insertion. */
    result_ready = true;
}
static void tx_scenario(void)
{
    hc_led_frame_t frame = {0};
    hc_led_tx_result_t result;
    hc_render_fault_t record;
    size_t slot = SIZE_MAX, next = SIZE_MAX;
    assert(hc_led_render_prepare() == ESP_OK);
    assert(!hc_tx_admission_allowed() && !hc_tx_admission_reserve());
    assert(hc_led_transport_service(&result) == ESP_OK && !result.returned && !result_calls);
    assert(hc_led_transport_prepare(&frame, 255, &slot) == ESP_OK && slot == 0);
    if (scenario == 15) {
        assert(hc_led_transport_submit(slot) == ESP_ERR_INVALID_STATE && !queue_calls);
        assert(hc_led_transport_discard(slot) == ESP_ERR_INVALID_STATE);
        assert(hc_led_transport_abort() == ESP_OK);
        return;
    }
    grant_fixture();
    if (scenario == 16 || scenario == 17 || scenario == 18 || scenario == 33) {
        if (scenario == 16) revoke_fixture();
        if (scenario == 17) emergency_fixture();
        if (scenario == 18) {
            assert(hc_tx_admission_reserve());
            assert(!hc_tx_admission_reserve());
            revoke_fixture();
            assert(s_tx_reserved && !hc_tx_admission_allowed() && !hc_tx_admission_reserve());
            assert(hc_tx_admission_release());
        }
        if (scenario == 33) {
            owner = &other_token;
            assert(!hc_tx_admission_reserve() && !hc_tx_admission_release() && !hc_tx_admission_revoke());
            assert(!hc_render_fault_publish(HC_RENDER_FAULT_TIMEOUT, ESP_ERR_TIMEOUT));
            assert(hc_led_transport_submit(slot) == ESP_ERR_INVALID_STATE);
            owner = &owner_token;
            revoke_fixture();
        }
        assert(hc_led_transport_submit(slot) == ESP_ERR_INVALID_STATE && !queue_calls);
        assert(hc_led_transport_abort() == ESP_OK);
        return;
    }
    if (scenario == 34 || scenario == 35) {
        inject_at_reservation = true;
        assert(hc_led_transport_submit(slot) == ESP_ERR_INVALID_STATE);
        assert(!inject_at_reservation && !s_tx_reserved && !queue_calls);
        assert(!hc_led_transport_has_outstanding());
        assert(hc_led_transport_abort() == ESP_OK);
        return;
    }
    if (scenario == 38) {
        assert(hc_render_fault_publish(HC_RENDER_FAULT_ENCODE, ESP_FAIL));
        ++now_us;
        assert(hc_render_fault_publish(HC_RENDER_FAULT_RESULT, ESP_ERR_INVALID_STATE));
        assert(hc_render_fault_get(&record) && record.count == 2);
        assert(record.first_reason == HC_RENDER_FAULT_ENCODE && record.first_error == ESP_FAIL);
        assert(record.last_reason == HC_RENDER_FAULT_RESULT && record.last_error == ESP_ERR_INVALID_STATE);
        assert(record.last_timestamp_us == record.first_timestamp_us + 1);
        grant_fixture(); /* Even a simulated grant cannot bypass a retained fault. */
        assert(!hc_tx_admission_allowed() && !hc_tx_admission_reserve());
        assert(hc_led_transport_submit(slot) == ESP_ERR_INVALID_STATE && !queue_calls);
        assert(hc_led_transport_abort() == ESP_OK);
        return;
    }
    esp_err_t err = hc_led_transport_submit(slot);
    assert(queue_calls == 1);
    if (scenario >= 19 && scenario <= 22) {
        assert(err != ESP_OK && !s_tx_reserved && !hc_led_transport_has_outstanding());
        assert(hc_render_fault_get(&record) && record.first_reason == HC_RENDER_FAULT_SUBMISSION);
        assert(!hc_tx_admission_allowed() && (safety_notifications & HC_NOTIFY_SAFETY_RENDER_FAULT));
        assert(hc_led_transport_prepare(&frame, 255, &next) == ESP_ERR_INVALID_STATE);
        assert(hc_led_transport_abort() == ESP_OK);
        return;
    }
    assert(err == (scenario == 23 ? ESP_FAIL : ESP_OK));
    assert(s_tx_reserved && hc_led_transport_has_outstanding());
    assert(!hc_tx_admission_reserve());
    assert(hc_led_transport_discard(slot) == ESP_ERR_INVALID_STATE);
    assert(hc_led_transport_abort() == ESP_ERR_INVALID_STATE);
    if (scenario == 24 || scenario == 25 || scenario == 28 || scenario == 29 || scenario == 30 || scenario == 31 || scenario == 32) {
        if (HC_LED_DMA_BUFFER_COUNT == 2U) {
            assert(hc_led_transport_prepare(&frame, 255, &next) == ESP_OK && next == 1);
            assert(hc_led_transport_submit(next) == ESP_ERR_INVALID_STATE && queue_calls == 1);
        } else assert(hc_led_transport_prepare(&frame, 255, &next) == ESP_ERR_NOT_FOUND);
    }
    now_us += HC_LED_TX_TIMEOUT_US - 1;
    assert(hc_led_transport_service(&result) == ESP_OK && !result.returned);
    if (scenario == 24 || scenario == 25) {
        ++now_us;
        assert(hc_led_transport_service(&result) == ESP_ERR_TIMEOUT && !result.returned);
        assert(s_tx_reserved && hc_led_transport_has_outstanding());
        assert(hc_led_transport_service(&result) == ESP_OK && !result.returned);
        assert(hc_render_fault_get(&record) && record.first_reason == HC_RENDER_FAULT_TIMEOUT && record.count == 1);
        if (scenario == 25) {
            /* No late result: never free/reuse uncertain DMA. Simulated reboot. */
            assert(hc_led_transport_abort() == ESP_ERR_INVALID_STATE);
            assert(hc_led_transport_prepare(&frame, 255, &next) == ESP_ERR_INVALID_STATE);
            for (unsigned i = 0; i < allocated; ++i) free(raw[i]);
            return;
        }
    }
    if (scenario == 28) {
        wrong_result = true;
        assert(hc_led_transport_service(&result) == ESP_ERR_INVALID_STATE && !result.returned);
        assert(s_tx_reserved && hc_render_fault_get(&record) && record.first_reason == HC_RENDER_FAULT_DESCRIPTOR);
    }
    if (scenario == 29) {
        result_error = true;
        assert(hc_led_transport_service(&result) == ESP_FAIL && !result.returned);
        assert(hc_led_transport_service(&result) == ESP_FAIL && !result.returned);
        assert(s_tx_reserved && hc_render_fault_get(&record) && record.first_reason == HC_RENDER_FAULT_RESULT && record.count == 1);
        result_error = false;
    }
    if (scenario == 30) {
        revoke_fixture();
        hc_led_transport_observe_permission();
        assert(s_tx_reserved);
        if (HC_LED_DMA_BUFFER_COUNT == 2U) assert(hc_led_transport_discard(next) == ESP_ERR_INVALID_STATE);
    }
    if (scenario == 31) {
        emergency_fixture();
        hc_led_transport_observe_permission();
        assert(s_tx_reserved);
    }
    if (scenario == 36) {
        post_cb(pending); /* Wake without a result must not release ownership. */
        assert(hc_led_transport_service(&result) == ESP_OK && !result.returned && s_tx_reserved);
    }
    if (scenario == 37) ++now_us;
    finish_dma();
    assert(render_notifications & HC_NOTIFY_RENDER_TX_DONE);
    assert(s_tx_reserved); /* Callback alone cannot release. */
    assert(hc_led_transport_service(&result) == (scenario == 37 ? ESP_ERR_TIMEOUT : ESP_OK) &&
           result.returned && result.slot == slot);
    const bool failed = scenario == 23 || scenario == 24 || scenario == 28 || scenario == 29 || scenario == 37;
    assert(result.successful == !failed);
    assert(!s_tx_reserved && !hc_led_transport_has_outstanding());
    if (failed) {
        assert(hc_render_fault_get(&record) && record.count == 1);
        assert(!hc_tx_admission_allowed() && (safety_notifications & HC_NOTIFY_SAFETY_RENDER_FAULT));
        assert(hc_led_transport_prepare(&frame, 255, &next) == ESP_ERR_INVALID_STATE);
        /* Safety consumes the retained fault; first cause cannot be replaced. */
        owner = &safety_token;
        assert(hc_emergency_publish(HC_EMERGENCY_RENDER_FAULT));
        assert(hc_emergency_publish(HC_EMERGENCY_UNIMPLEMENTED));
        owner = &owner_token;
        hc_emergency_state_t latch;
        assert(hc_emergency_get(&latch) && latch.latched && latch.reason == HC_EMERGENCY_RENDER_FAULT);
    }
    if (scenario == 26 || scenario == 27 || scenario == 30 || scenario == 31) {
        assert(!hc_tx_admission_allowed() && !hc_tx_admission_reserve());
        assert(hc_led_transport_prepare(&frame, 255, &next) == ESP_OK);
        assert(hc_led_transport_submit(next) == ESP_ERR_INVALID_STATE && queue_calls == 1);
    }
    if (scenario == 32) {
        /* Reuse only after the matching result; next transaction is distinct. */
        if (HC_LED_DMA_BUFFER_COUNT == 1U) assert(hc_led_transport_prepare(&frame, 255, &next) == ESP_OK);
        assert(hc_led_transport_submit(next) == ESP_OK && queue_calls == 2);
        finish_dma();
        assert(hc_led_transport_service(&result) == ESP_OK && result.returned && result.successful && result.slot == next);
    }
    assert(calls == HC_LED_DMA_BUFFER_COUNT);
    assert(hc_led_transport_abort() == ESP_OK && allocated == freed);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    scenario = atoi(argv[1]);
    assert(scenario >= 0 && scenario < 39);
    assert(hc_emergency_init());
    assert(!hc_emergency_init());
    if (scenario >= 15) {
        tx_scenario();
        printf("PASS count=%u scenario=%d\n", (unsigned)HC_LED_DMA_BUFFER_COUNT, scenario);
        return 0;
    }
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
