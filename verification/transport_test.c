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
#include "hc_render_schedule.h"
#include "diagnostic_config.h"
#include "animation_config.h"
#include "animation_registry.h"
#if HC_DIAG_TEST_BLACK_FRAME_TX || HC_DIAG_TEST_STATIC_DIRTY
#include <setjmp.h>
#include "hc_task_entries.h"
#include "hc_commands.h"
#endif
/* Include the actual arbiter in this host translation unit to inject permission
 * privately for old scenarios. Black-frame scenarios use the real test grant. */
#include "hc_emergency.c"

static int scenario, core = 1, owner_token, other_token, device_token;
static TaskHandle_t owner = &owner_token;
static bool bus, device;
static int control_token, safety_token, lock_depth;
static int64_t now_us = 1000;
static unsigned queue_calls, result_calls;
#if HC_DIAG_TEST_DYNAMIC_30FPS
static int64_t dynamic_queued_us;
static uint8_t dynamic_first_pixel[12];
#endif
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
        if (scenario == 34 || scenario == 76) revoke_fixture();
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
static int timer_token;
static bool timer_created, timer_active, timer_start_error, snapshot_busy;
static uint64_t timer_due, render_ack;
static void (*timer_callback)(void *);
static void *timer_arg;
static hc_render_snapshot_t render_snapshot;
static hc_render_state_t production_mailbox;
bool hc_snapshots_peek_render(hc_render_state_t *out)
{
    *out = production_mailbox;
    return production_mailbox.valid;
}
#if HC_DIAG_TEST_BLACK_FRAME_TX
static jmp_buf control_exit;
static unsigned black_complete_logs, black_abort_logs, black_start_logs, black_ack_calls;
static int64_t black_queued_us;
static bool control_aborted;
#elif HC_DIAG_TEST_STATIC_DIRTY
static jmp_buf control_exit;
static unsigned static_start_logs, static_complete_logs, static_abort_logs, static_duplicate_logs;
static unsigned static_snapshot_attempts;
static int64_t static_queued_us;
static bool control_aborted;
#endif

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    assert(!timer_created && args->dispatch_method == ESP_TIMER_TASK && args->callback && args->arg == &owner_token);
    if (scenario == 39) return ESP_FAIL;
    timer_created = true; timer_callback = args->callback; timer_arg = args->arg;
    *out = &timer_token; return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t timeout_us)
{
    assert(timer == &timer_token && timer_created && !timer_active && timeout_us > 0);
    if (timer_start_error) return ESP_FAIL;
    timer_active = true; timer_due = now_us + timeout_us; return ESP_OK;
}
esp_err_t esp_timer_stop(esp_timer_handle_t timer)
{
    assert(timer == &timer_token && timer_created);
    if (!timer_active) return ESP_ERR_INVALID_STATE;
    timer_active = false; return ESP_OK;
}
esp_err_t esp_timer_delete(esp_timer_handle_t timer)
{
    assert(timer == &timer_token && timer_created && !timer_active);
    timer_created = false; return ESP_OK;
}
bool hc_snapshots_publish_render_metrics(const hc_render_snapshot_t *s)
{
    assert(owner == &owner_token && !lock_depth);
    if (snapshot_busy) return false;
    render_snapshot = *s; return true;
}
bool hc_snapshots_get_render_ack(uint64_t *frame_id) { *frame_id = render_ack; return true; }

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
void mock_log(const char *tag, const char *fmt, ...)
{
    (void)tag; (void)fmt;
#if HC_DIAG_TEST_BLACK_FRAME_TX
    if (strstr(fmt, "BLACK TX COMPLETE:")) ++black_complete_logs;
    if (strstr(fmt, "BLACK TX ABORT:")) ++black_abort_logs;
    if (strstr(fmt, "BLACK TX START:")) ++black_start_logs;
#elif HC_DIAG_TEST_STATIC_DIRTY
    if (strstr(fmt, "STATIC DIRTY START:")) ++static_start_logs;
    if (strstr(fmt, "STATIC DIRTY COMPLETE:")) ++static_complete_logs;
    if (strstr(fmt, "STATIC DIRTY ABORT:")) ++static_abort_logs;
    if (strstr(fmt, "STATIC DIRTY duplicate revision")) ++static_duplicate_logs;
#endif
}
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
#if HC_DIAG_TEST_BLACK_FRAME_TX
    assert(queue_calls == 1);
    const uint8_t *payload = trans->tx_buffer;
    for (size_t i = 0; i < HC_LED_ENCODED_DATA_BYTES; ++i) assert(payload[i] == 0x88U);
    for (size_t i = HC_LED_ENCODED_DATA_BYTES; i < HC_LED_DMA_BUFFER_BYTES; ++i) assert(payload[i] == 0U);
    black_queued_us = now_us;
    if (scenario == 67) return ESP_ERR_INVALID_ARG;
    if (scenario == 71) emergency_fixture();
    if (scenario == 68) { pending = trans; return ESP_FAIL; }
#elif HC_DIAG_TEST_STATIC_DIRTY
    assert(queue_calls <= 3U);
    const int64_t due = s_static_deadline_us - HC_DIAG_STATIC_WINDOW_US + (queue_calls - 1U) * 1000000;
    assert(now_us >= due && now_us < due + 500000);
    const uint8_t *payload = trans->tx_buffer;
    const unsigned color[] = {HC_LED_SWAP_RG ? 0xAAU : 0x55U, HC_LED_SWAP_RG ? 0x55U : 0xAAU, 0x0FU};
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        for (size_t c = 0; c < 3; ++c) {
            const unsigned v = queue_calls == 2U ? color[c] : 0U;
            for (int bit = 7; bit >= 1; bit -= 2) {
                const unsigned expected = ((v & (1U << bit)) ? 0xC0U : 0x80U) |
                    ((v & (1U << (bit - 1))) ? 0x0CU : 0x08U);
                assert(*payload++ == expected);
            }
        }
    }
    for (size_t i = 0; i < HC_LED_RESET_PADDING_BYTES; ++i) assert(*payload++ == 0U);
    static_queued_us = now_us;
    if (scenario == 85 && queue_calls == 2U) return ESP_ERR_INVALID_ARG;
    if (scenario == 86 && queue_calls == 2U) { pending = trans; return ESP_FAIL; }
    if (scenario == 89 && queue_calls == 2U) emergency_fixture();
#elif HC_DIAG_TEST_DYNAMIC_30FPS
    dynamic_queued_us = now_us;
    if (queue_calls == 1U) memcpy(dynamic_first_pixel, trans->tx_buffer, sizeof dynamic_first_pixel);
    if (queue_calls == 2U) assert(memcmp(dynamic_first_pixel, trans->tx_buffer, sizeof dynamic_first_pixel) != 0);
#endif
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
        assert(latch.cause_flags == ((1U << HC_EMERGENCY_RENDER_FAULT) | (1U << HC_EMERGENCY_UNIMPLEMENTED)));
        assert(latch.cause_occurrences[HC_EMERGENCY_RENDER_FAULT] == 1U &&
               latch.cause_occurrences[HC_EMERGENCY_UNIMPLEMENTED] == 1U);
        assert(!hc_emergency_publish(HC_EMERGENCY_OVERCURRENT)); /* wrong owner */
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

static esp_err_t render_source(hc_led_frame_t *frame, uint64_t elapsed, const hc_frame_metadata_t *metadata)
{
    assert(metadata->kind != HC_FRAME_BLACK && elapsed <= (uint64_t)now_us);
    if (scenario == 49 || scenario == 52) return ESP_FAIL;
    if (scenario == 54) now_us += 40000;
    return hc_led_frame_set_pixel(frame, 0, (uint8_t)metadata->request_revision, 0x11, 0x22);
}
static hc_render_job_t job(uint64_t revision, uint32_t period, bool mandatory)
{
    return (hc_render_job_t){.metadata = {.request_revision = revision, .settings_revision = revision,
        .power_revision = 7, .kind = HC_FRAME_USER, .mandatory = mandatory},
        .period_us = period, .brightness = 255, .source = render_source};
}
static void service(void) { (void)hc_led_render_service(); }
static void finish_render(void) { finish_dma(); service(); }
static void wake_at(uint64_t when)
{
    assert(when >= (uint64_t)now_us);
    now_us = (int64_t)when;
    if (timer_active && timer_due <= when) {
        timer_active = false;
        timer_callback(timer_arg);
        assert(render_notifications & HC_NOTIFY_RENDER_TIMER);
    }
    service();
}
static void render_scenario(void)
{
    if (scenario == 39) {
        assert(hc_led_render_prepare() == ESP_FAIL && !bus && !device && allocated == freed);
        return;
    }
    assert(hc_led_render_prepare() == ESP_OK && timer_created);
    hc_render_job_t j = job(1, 0, false);
    assert(hc_led_render_request(&j) == ESP_ERR_INVALID_STATE); /* not RELEASED */
    service();
    assert(render_snapshot.valid && render_snapshot.transport_status == HC_SUBSYSTEM_READY && !render_snapshot.tx_permission);
    assert(render_snapshot.free_count == HC_LED_DMA_BUFFER_COUNT && render_snapshot.driver_khz == 3200 && render_snapshot.max_transfer_bytes == 12276);
    assert(!render_snapshot.requested_valid && !render_snapshot.render_time.count && !queue_calls);
    assert(hc_led_render_request(&j) == ESP_ERR_INVALID_STATE); /* no production grant */
    if (scenario == 40) {
        assert(hc_led_render_arm_wake() && timer_due == (uint64_t)now_us + 50000);
        wake_at(timer_due);
        assert(!queue_calls && !render_snapshot.prepared && !render_snapshot.submitted && !render_snapshot.completed);
        hc_led_render_abort(); assert(!timer_created && !bus && allocated == freed); return;
    }
    grant_fixture();
    if (scenario == 51) {
        hc_render_job_t invalid = job(1, 1000, false);
        assert(hc_led_render_request(&invalid) == ESP_ERR_INVALID_ARG);
        invalid = j; invalid.source = NULL;
        assert(hc_led_render_request(&invalid) == ESP_ERR_INVALID_ARG);
        invalid = j; invalid.metadata.emergency_generation = 1;
        assert(hc_led_render_request(&invalid) == ESP_ERR_INVALID_STATE);
        owner = &other_token;
        assert(hc_led_render_request(&j) == ESP_ERR_INVALID_STATE);
        assert(!hc_led_render_arm_wake()); owner = &owner_token;
        hc_led_render_abort(); assert(!queue_calls && !timer_created); return;
    }
    if (scenario == 42 || scenario == 43 || scenario == 44 || scenario == 54) j.period_us = HC_RENDER_30FPS_PERIOD_US;
    if (scenario == 45 || scenario == 46 || scenario == 47 || scenario == 52) j.metadata.mandatory = true;
    assert(hc_led_render_request(&j) == ESP_OK);
    const uint64_t epoch = now_us;
    if (scenario == 50) snapshot_busy = true;
    service();
    if (scenario == 49 || scenario == 52) {
        assert(!queue_calls && render_snapshot.fault_count == 1 && render_snapshot.first_fault == HC_RENDER_FAULT_SOURCE);
        if (scenario == 52) assert(render_snapshot.mandatory_completion.valid && render_snapshot.mandatory_completion.result == HC_FRAME_FAILED);
        hc_led_render_abort(); return;
    }
    if (scenario == 54) {
        assert(!queue_calls && render_snapshot.prepared == 1 && render_snapshot.dropped == 1 && render_snapshot.missed == 1);
        assert(hc_led_render_arm_wake() && timer_due == epoch + 66666U);
        hc_led_render_abort(); return;
    }
    if (scenario == 50) {
        assert(render_snapshot.prepared == 0 && queue_calls == 1);
        assert(hc_led_render_arm_wake() && timer_due == epoch + 10000);
        snapshot_busy = false; wake_at(timer_due);
    }
    assert(queue_calls == 1 && pending && render_snapshot.prepared == 1 && render_snapshot.submitted == 1);
    assert(render_snapshot.prepared_valid && render_snapshot.submitted_valid && !render_snapshot.completed_valid);
    assert(render_snapshot.outstanding_count == 1 && render_snapshot.max_outstanding == 1);
    if (scenario == 48) {
        timer_start_error = true;
        assert(!hc_led_render_arm_wake() && !hc_tx_admission_allowed());
        service(); assert(render_snapshot.first_fault == HC_RENDER_FAULT_TIMER);
        finish_render(); assert(!render_snapshot.outstanding_count);
    } else if (scenario == 47) {
        assert(hc_led_render_arm_wake() && timer_due == epoch + 50000);
        wake_at(timer_due); assert(hc_led_render_arm_wake() && timer_due == epoch + 100000);
        wake_at(timer_due);
        assert(render_snapshot.quarantine_count == 1 && render_snapshot.timeouts == 1 && !render_snapshot.completed);
        assert(render_snapshot.mandatory_completion.valid && render_snapshot.mandatory_completion.result == HC_FRAME_FAILED);
        assert(hc_led_transport_abort() == ESP_ERR_INVALID_STATE);
        ++now_us; finish_render();
        assert(!render_snapshot.quarantine_count && render_snapshot.returned == 1 && render_snapshot.completed == 0);
    } else if (scenario == 46) {
        revoke_fixture(); service();
        assert(render_snapshot.outstanding_count == 1 && render_snapshot.mandatory_completion.valid && render_snapshot.mandatory_completion.result == HC_FRAME_INTERRUPTED);
        ++now_us; finish_render();
        assert(render_snapshot.completed == 1 && render_snapshot.latest_completion.result == HC_FRAME_INTERRUPTED);
        assert(render_snapshot.mandatory_completion.result == HC_FRAME_INTERRUPTED);
    } else if (scenario == 42 || scenario == 44) {
        assert(hc_led_render_arm_wake());
        const uint64_t due1 = epoch + 33333;
        assert(timer_due == (HC_LED_DMA_BUFFER_COUNT == 2 ? due1 - 9000 : due1));
        if (HC_LED_DMA_BUFFER_COUNT == 2) {
            wake_at(timer_due);
            assert(render_snapshot.prepared == 2 && render_snapshot.ready_count == 1 && queue_calls == 1 && render_snapshot.outstanding_count == 1);
            if (scenario == 44) {
                j.metadata.request_revision = 2;
                assert(hc_led_render_request(&j) == ESP_OK);
                service(); assert(render_snapshot.dropped == 1 && render_snapshot.prepared_revision == 2);
            }
        } else if (scenario == 44) {
            j.metadata.request_revision = 2; assert(hc_led_render_request(&j) == ESP_OK);
        }
        now_us = (int64_t)(epoch + 26960); finish_render();
        assert(queue_calls == 1);
        assert(hc_led_render_arm_wake() && timer_due == due1);
        wake_at(due1);
        assert(queue_calls == 2 && render_snapshot.submitted_revision == (scenario == 44 ? 2U : 1U));
        for (unsigned n = 1; n <= 30; ++n) {
            const uint64_t current = epoch + (uint64_t)n * 1000000U / 30U;
            const uint64_t next = epoch + (uint64_t)(n+1U) * 1000000U / 30U;
            assert(hc_led_render_arm_wake());
            if (HC_LED_DMA_BUFFER_COUNT == 2 && n < 30) {
                assert(timer_due == next - 9000); wake_at(timer_due);
                assert(render_snapshot.ready_count == 1 && queue_calls == n+1U);
            }
            now_us = (int64_t)(current + 26960); finish_render();
            if (n < 30) { assert(hc_led_render_arm_wake() && timer_due == next); wake_at(timer_due); }
        }
        assert(queue_calls == 31 && render_snapshot.completed == 31 && render_snapshot.missed == 0);
        assert(render_snapshot.frame_interval.count == 30 && render_snapshot.frame_interval.sum_us == 1000000);
    } else if (scenario == 43) {
        now_us = (int64_t)(epoch + 26960); finish_render();
        wake_at(epoch + 10000000);
        assert(queue_calls == 2 && render_snapshot.missed == 299);
        service(); assert(queue_calls == 2);
        ++now_us; finish_render();
    } else if (scenario == 45) {
        now_us = (int64_t)(epoch + 26960); finish_render();
        assert(render_snapshot.mandatory_completion.valid && render_snapshot.mandatory_completion.result == HC_FRAME_COMPLETED);
        j.metadata.request_revision = 2; j.metadata.mandatory = false;
        assert(hc_led_render_request(&j) == ESP_ERR_INVALID_STATE);
        render_ack = render_snapshot.mandatory_completion.frame_id + 1U;
        service(); assert(render_snapshot.mandatory_completion.valid);
        render_ack = render_snapshot.mandatory_completion.frame_id;
        service(); assert(!render_snapshot.mandatory_completion.valid);
        assert(hc_led_render_request(&j) == ESP_OK); service();
        ++now_us; finish_render(); assert(render_snapshot.completed == 2);
    } else if (scenario == 53) {
        /* A mandatory static endpoint behind an ordinary outstanding frame. */
        j = job(2, 0, true); assert(hc_led_render_request(&j) == ESP_OK);
        service(); assert(queue_calls == 1 && !render_snapshot.missed);
        if (HC_LED_DMA_BUFFER_COUNT == 1) assert(render_snapshot.prepared == 1);
        assert(hc_led_render_arm_wake() && timer_due > (uint64_t)now_us);
        now_us = (int64_t)(epoch + 26960); finish_render();
        assert(queue_calls == 2 && render_snapshot.submitted_revision == 2);
        ++now_us; finish_render(); assert(render_snapshot.mandatory_completion.valid);
    } else {
        now_us = (int64_t)(epoch + 26960); finish_render();
        assert(render_snapshot.completed == 1 && render_snapshot.completed_revision == 1 && render_snapshot.tx_time.sum_us == 26960);
        wake_at(epoch + 1000000); assert(queue_calls == 1 && !render_snapshot.scheduling_active);
        assert(hc_led_render_request(&j) == ESP_ERR_INVALID_STATE); /* duplicate revision */
        j.metadata.request_revision = 2; assert(hc_led_render_request(&j) == ESP_OK);
        service(); assert(queue_calls == 2); ++now_us; finish_render();
    }
    assert(calls == HC_LED_DMA_BUFFER_COUNT && !hc_led_transport_has_outstanding());
    hc_led_render_abort(); assert(!timer_created && !bus && allocated == freed);
}

#if HC_DIAG_TEST_HEADLESS_RENDER
static void check_headless_frame(unsigned phase)
{
    const uint8_t *p = visible[0];
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        const uint8_t value = (uint8_t)(i + phase);
        const uint8_t g = value, r = (uint8_t)(value ^ 0x55U), b = (uint8_t)~value;
        const uint8_t colors[] = {HC_LED_SWAP_RG ? r : g, HC_LED_SWAP_RG ? g : r, b};
        for (size_t c = 0; c < 3; ++c) {
            const unsigned v = (unsigned)colors[c] * 128U / 255U;
            for (int bit = 7; bit >= 1; bit -= 2) {
                const unsigned expected = ((v & (1U << bit)) ? 0xC0U : 0x80U) |
                    ((v & (1U << (bit - 1))) ? 0x0CU : 0x08U);
                assert(*p++ == expected);
            }
        }
    }
    for (size_t i = 0; i < HC_LED_RESET_PADDING_BYTES; ++i) assert(*p++ == 0U);
}

static void check_headless_idle(void)
{
    assert(!queue_calls && !pending && !hc_led_transport_has_outstanding());
    assert(!render_snapshot.submitted && !render_snapshot.completed && !render_snapshot.returned);
    assert(!render_snapshot.tx_permission && !render_snapshot.requested_valid &&
           !render_snapshot.prepared_valid && !render_snapshot.completed_valid);
    assert(!render_snapshot.latest_completion.valid && !render_snapshot.mandatory_completion.valid);
    assert(render_snapshot.free_count == HC_LED_DMA_BUFFER_COUNT && !render_snapshot.ready_count &&
           !render_snapshot.quarantine_count && calls == HC_LED_DMA_BUFFER_COUNT);
}

static void headless_scenario(void)
{
    assert(hc_led_render_prepare() == ESP_OK);
    hc_render_job_t j = job(1, 0, false);
    const uint64_t epoch = now_us;
    if (scenario == 57) emergency_fixture();
    if (scenario == 59) grant_fixture();
    service();
    assert(hc_led_render_request(&j) == ESP_ERR_INVALID_STATE);
    check_headless_idle();
    if (scenario == 57 || scenario == 59) {
        assert(!render_snapshot.prepared);
        if (scenario == 59) assert(render_snapshot.first_fault == HC_RENDER_FAULT_ADMISSION);
    } else {
        assert(render_snapshot.prepared == 1);
        check_headless_frame(0);
        if (scenario == 55) {
            for (unsigned n = 1; n < 300; ++n) {
                const uint64_t due = epoch + (uint64_t)n * 1000000U / 30U;
                assert(hc_led_render_arm_wake() && timer_due == due);
                wake_at(due);
                assert(render_snapshot.prepared == n + 1U && !render_snapshot.missed);
                check_headless_frame(n);
                check_headless_idle();
            }
            assert(hc_led_render_arm_wake() && timer_due == epoch + 10000000);
            wake_at(timer_due);
            assert(render_snapshot.prepared == 300 && !render_snapshot.missed);
        } else if (scenario == 56) {
            wake_at(epoch + 1000000);
            assert(render_snapshot.prepared == 2 && render_snapshot.missed == 29);
            check_headless_frame(30);
            service(); assert(render_snapshot.prepared == 2);
            wake_at(epoch + 10000000);
            assert(render_snapshot.prepared == 2 && render_snapshot.missed == 298);
        } else if (scenario == 58) {
            emergency_fixture();
            wake_at(epoch + 33333);
            assert(render_snapshot.prepared == 1);
        } else if (scenario == 60) {
            timer_start_error = true;
            assert(!hc_led_render_arm_wake());
            service();
            assert(render_snapshot.prepared == 1 && render_snapshot.first_fault == HC_RENDER_FAULT_TIMER);
        } else if (scenario == 61) {
            grant_fixture();
            assert(hc_led_render_request(&j) == ESP_ERR_INVALID_STATE);
            wake_at(epoch + 33333);
            assert(render_snapshot.prepared == 1 && render_snapshot.first_fault == HC_RENDER_FAULT_ADMISSION);
        } else assert(false);
    }
    const uint64_t prepared = render_snapshot.prepared;
    wake_at(epoch + 20000000);
    assert(render_snapshot.prepared == prepared);
    check_headless_idle();
    hc_led_render_abort();
    assert(!timer_created && !bus && allocated == freed);
}
#endif

#if HC_DIAG_TEST_BLACK_FRAME_TX || HC_DIAG_TEST_STATIC_DIRTY
/* Exercise the actual Control task entry with a deterministic cooperative
 * scheduler. SDK, bootstrap barrier and snapshot mutex are host fixtures. */
bool hc_tasks_progress_start(hc_task_id_t id) { assert(id == HC_TASK_CONTROL); return true; }
bool hc_tasks_progress_complete(hc_task_id_t id) { assert(id == HC_TASK_CONTROL); return true; }
bool hc_tasks_progress_failed(hc_task_id_t observer, hc_task_id_t target)
{ assert(observer == HC_TASK_CONTROL); (void)target; return false; }
bool hc_tasks_mandatory_progress_ready(void) { return true; }
bool hc_tasks_mark_entry_started(hc_task_id_t id) { return id == HC_TASK_CONTROL; }
bool hc_bootstrap_acknowledge_task(hc_task_id_t id) { return id == HC_TASK_CONTROL; }
bool hc_bootstrap_wait_prepare(hc_task_id_t id) { return id == HC_TASK_CONTROL; }
bool hc_bootstrap_mark_prepared(hc_task_id_t id) { return id == HC_TASK_CONTROL; }
bool hc_bootstrap_wait_task_release(hc_task_id_t id) { return id == HC_TASK_CONTROL && scenario != 77 && scenario != 82; }
bool hc_bootstrap_mark_operation(hc_task_id_t id) { return id == HC_TASK_CONTROL; }
bool hc_tasks_mark_aborted(hc_task_id_t id) { assert(id == HC_TASK_CONTROL); control_aborted = true; return true; }
void vTaskSuspend(TaskHandle_t task) { assert(!task && control_aborted); longjmp(control_exit, 1); }
/* The isolated diagnostic profiles start from accepted inactive commands.
 * A latched trip in that state does not repeat either GPIO operation. */
int gpio_set_level(int pin, uint32_t level)
{
    (void)pin; (void)level;
    assert(false);
    return ESP_FAIL;
}
bool hc_snapshots_publish_control(const hc_control_state_t *s)
{
    assert(owner == &control_token && !lock_depth && s->settings_valid &&
           s->standby && !s->measurement_context.valid);
    return true;
}
bool hc_tasks_mark_control_status(hc_subsystem_status_t status)
{
    assert(owner == &control_token && status == HC_SUBSYSTEM_DEGRADED);
    return true;
}
void vTaskDelay(TickType_t ticks) { (void)ticks; assert(false); }
bool hc_commands_receive(hc_command_t *command) { (void)command; return false; }
bool hc_commands_record_completion(const hc_command_t *command, hc_command_result_t result)
{ (void)command; (void)result; assert(false); return false; }
bool hc_snapshots_get_render_metrics(hc_render_snapshot_t *copy)
{
    assert(owner == &control_token && !lock_depth);
    if (scenario == 74) return false;
#if HC_DIAG_TEST_STATIC_DIRTY
    ++static_snapshot_attempts;
    if (scenario == 93 || (scenario == 92 && static_snapshot_attempts == 1U)) return false;
#endif
    *copy = render_snapshot; return true;
}
#if HC_DIAG_TEST_BLACK_FRAME_TX
bool hc_snapshots_ack_render_completion(uint64_t frame_id)
{
    assert(owner == &control_token && !lock_depth && !hc_tx_admission_allowed());
    assert(render_snapshot.mandatory_completion.valid && frame_id == render_snapshot.mandatory_completion.frame_id);
    ++black_ack_calls;
    if (scenario == 73 && black_ack_calls == 1U) return false;
    if (scenario == 78) return false;
    render_ack = frame_id;
    return true;
}
BaseType_t xTaskNotifyWaitIndexed(UBaseType_t index, uint32_t clear_on_entry,
                                 uint32_t clear_on_exit, uint32_t *value, TickType_t wait)
{
    assert(owner == &control_token && index == HC_NOTIFY_INDEX && !clear_on_entry && clear_on_exit == UINT32_MAX);
    if (black_complete_logs || black_abort_logs) {
        assert(wait == 5U);
        longjmp(control_exit, 1);
    }
    assert(wait == 1U);
    assert(now_us <= 300000);
    int64_t duplicate = -1;
    assert(!hc_tx_admission_grant_black_test(&duplicate) && duplicate == -1);
    now_us += 10000;
    if (scenario == 66 && now_us >= s_black_deadline_us) {
        /* Expiry inhibits independently of the Control polling/revoke path. */
        owner = &owner_token;
        assert(!hc_tx_admission_allowed() && !hc_tx_admission_reserve());
        service();
        assert(!queue_calls);
        owner = &control_token;
    }
    if (scenario != 66) {
        owner = &owner_token;
        if (scenario == 63 && !queue_calls) {
            hc_render_job_t invalid = job(1U, 0U, true);
            assert(hc_led_render_request(&invalid) == ESP_ERR_INVALID_ARG);
            invalid.metadata.kind = HC_FRAME_BLACK;
            invalid.metadata.settings_revision = invalid.metadata.power_revision = 0;
            invalid.source = NULL;
            invalid.restart_effect = true;
            invalid.brightness = 128U;
            assert(hc_led_render_request(&invalid) == ESP_ERR_INVALID_ARG);
            invalid.brightness = 255U;
            invalid.metadata.mandatory = false;
            assert(hc_led_render_request(&invalid) == ESP_ERR_INVALID_ARG);
        }
        if (scenario == 70 || scenario == 76) inject_at_reservation = true;
        if (pending && scenario != 69 && now_us - black_queued_us >= 27000) {
            if (scenario == 72 && !result_ready && !render_snapshot.fault_count) wrong_result = true;
            finish_dma();
        }
        if (scenario == 75) {
            timer_start_error = true;
            assert(!hc_led_render_arm_wake());
        }
        service();
        if (queue_calls) assert(!hc_tx_admission_reserve());
        owner = &control_token;
    }
    *value = control_notifications;
    control_notifications = 0;
    return pdTRUE;
}

static void black_scenario(void)
{
    assert(hc_led_render_prepare() == ESP_OK);
    service(); /* no grant, no submission */
    assert(!queue_calls && !hc_tx_admission_allowed());
    int64_t deadline = -1;
    assert(!hc_tx_admission_grant_black_test(&deadline) && deadline == -1);
    if (scenario == 64) emergency_fixture();
    if (scenario == 65) assert(hc_render_fault_publish(HC_RENDER_FAULT_SOURCE, ESP_FAIL));
    owner = &control_token;
    if (setjmp(control_exit) == 0) hc_task_control_entry(NULL);
    assert(owner == &control_token && !hc_tx_admission_allowed());
    if (scenario == 77) assert(control_aborted && !black_start_logs && !black_abort_logs);
    else if (scenario == 62 || scenario == 63 || scenario == 73) {
        assert(black_complete_logs == 1U && !black_abort_logs && black_start_logs == 1U);
        assert(render_ack && black_ack_calls == (scenario == 73 ? 2U : 1U));
    } else assert(!black_complete_logs && black_abort_logs == 1U);
    if (s_black_granted) assert(!hc_tx_admission_grant_black_test(&deadline));
    owner = &owner_token;
    /* No new admission even after a late matching descriptor returns. */
    if (scenario == 69) {
        assert(render_snapshot.quarantine_count == 1U && render_snapshot.timeouts == 1U);
        assert(pending && render_snapshot.completed == 0U);
        finish_dma();
    }
    if (pending) { result_error = false; wrong_result = false; if (!result_ready) finish_dma(); }
    service();
    const bool submitted = scenario == 62 || scenario == 63 || scenario == 68 || scenario == 69 ||
        scenario == 71 || scenario == 72 || scenario == 73 || scenario == 74 || scenario == 78;
    assert(queue_calls == (submitted || scenario == 67 ? 1U : 0U));
    if (scenario == 62 || scenario == 63 || scenario == 73) {
        assert(render_snapshot.prepared == 1U && render_snapshot.submitted == 1U &&
               render_snapshot.completed == 1U && render_snapshot.returned == 1U);
        assert(render_snapshot.latest_completion.result == HC_FRAME_COMPLETED && !render_snapshot.mandatory_completion.valid);
        assert(!render_snapshot.fault_count && !render_snapshot.quarantine_count);
    }
    if (scenario == 67 || scenario == 68) assert(render_snapshot.first_fault == HC_RENDER_FAULT_SUBMISSION);
    if (scenario == 69) assert(render_snapshot.first_fault == HC_RENDER_FAULT_TIMEOUT && !render_snapshot.completed);
    if (scenario == 72) assert(render_snapshot.first_fault == HC_RENDER_FAULT_DESCRIPTOR && !render_snapshot.completed);
    if (scenario == 75) assert(render_snapshot.first_fault == HC_RENDER_FAULT_TIMER);
    if (scenario == 70 || scenario == 71 || scenario == 76)
        assert(render_snapshot.latest_completion.result == HC_FRAME_INTERRUPTED);
    if (scenario == 74 || scenario == 78) assert(render_snapshot.mandatory_completion.valid && !render_ack);
    assert(!hc_tx_admission_reserve() && !hc_led_transport_has_outstanding());
    assert(render_snapshot.free_count == HC_LED_DMA_BUFFER_COUNT);
    const unsigned before = queue_calls;
    wake_at((uint64_t)now_us + 1000000U);
    assert(queue_calls == before && !hc_tx_admission_allowed());
    hc_led_render_abort();
    assert(!timer_created && !bus && allocated == freed);
}
#elif HC_DIAG_TEST_STATIC_DIRTY
BaseType_t xTaskNotifyWaitIndexed(UBaseType_t index, uint32_t clear_on_entry,
                                 uint32_t clear_on_exit, uint32_t *value, TickType_t wait)
{
    assert(owner == &control_token && index == HC_NOTIFY_INDEX && !clear_on_entry && clear_on_exit == UINT32_MAX);
    if (static_complete_logs || static_abort_logs) {
        assert(wait == 5U);
        longjmp(control_exit, 1);
    }
    assert(wait == 5U && now_us <= 4100000);
    int64_t duplicate = -1;
    assert(!hc_tx_admission_grant_static_test(&duplicate) && duplicate == -1);
    assert(!hc_tx_admission_static_done()); /* wrong owner */
    const int64_t epoch = s_static_deadline_us - HC_DIAG_STATIC_WINDOW_US;
    const int64_t end = now_us + 50000;
    while (now_us < end) {
        now_us += 10000;
        if (scenario == 83 && now_us < s_static_deadline_us) continue;
        if (scenario == 84 && now_us < epoch + 1000000) continue;
        owner = &owner_token;
        if (scenario == 83) assert(!hc_tx_admission_allowed() && !hc_tx_admission_reserve());
        if (scenario == 80 && !queue_calls) {
            hc_render_job_t invalid = job(1U, 0U, false);
            assert(hc_led_render_request(&invalid) == ESP_ERR_INVALID_ARG);
            assert(!hc_tx_admission_static_done());
        }
        if (scenario == 88 && now_us >= epoch + 750000 && hc_tx_admission_allowed()) revoke_fixture();
        if (scenario == 94 && queue_calls == 1U && now_us >= epoch + 1000000) inject_at_reservation = true;
        if (pending && !result_ready && !(scenario == 87 && queue_calls == 2U) &&
            now_us - static_queued_us >= 27000) {
            if (scenario == 90 && queue_calls == 2U) wrong_result = true;
            finish_dma();
        }
        if (scenario == 91 && now_us >= epoch + 700000 && !timer_start_error) {
            timer_start_error = true;
            assert(!hc_led_render_arm_wake());
        }
        if (scenario == 95 && now_us >= epoch + 1900000) snapshot_busy = true;
        wake_at((uint64_t)now_us);
        if (!timer_start_error) assert(hc_led_render_arm_wake());
        if (scenario == 80 && queue_calls == 3U && !pending) assert(!hc_tx_admission_reserve());
        owner = &control_token;
    }
    *value = control_notifications;
    control_notifications = 0;
    return pdTRUE;
}

static void static_scenario(void)
{
    assert(hc_led_render_prepare() == ESP_OK);
    service();
    int64_t deadline = -1;
    assert(!queue_calls && !hc_tx_admission_allowed());
    assert(!hc_tx_admission_grant_static_test(&deadline) && deadline == -1);
    if (scenario == 81) emergency_fixture();
    owner = &control_token;
    if (setjmp(control_exit) == 0) hc_task_control_entry(NULL);
    assert(owner == &control_token && !hc_tx_admission_allowed());
    const bool success = scenario == 79 || scenario == 80 || scenario == 92;
    if (scenario == 82) assert(control_aborted && !static_start_logs && !static_abort_logs);
    else if (success) {
        assert(static_start_logs == 1U && static_complete_logs == 1U && !static_abort_logs);
        assert(static_duplicate_logs == 3U && s_static_reservations == 3U && s_static_done);
        assert(now_us >= s_static_deadline_us - 1000000 && now_us < s_static_deadline_us);
    } else assert(!static_complete_logs && static_abort_logs == 1U);
    if (s_static_granted) assert(!hc_tx_admission_grant_static_test(&deadline));
    owner = &owner_token;
    if (scenario == 87) assert(render_snapshot.quarantine_count == 1U && render_snapshot.timeouts == 1U);
    if (pending && !result_ready) finish_dma();
    wrong_result = false;
    snapshot_busy = false;
    service();
    if (success) {
        assert(queue_calls == 3U && render_snapshot.prepared == 3U && render_snapshot.completed == 3U &&
               render_snapshot.submitted == 3U && render_snapshot.returned == 3U && !render_snapshot.fault_count &&
               render_snapshot.completed_revision == 3U && !render_snapshot.mandatory_completion.valid);
    }
    if (scenario == 81 || scenario == 82 || scenario == 83 || scenario == 84) assert(!queue_calls);
    if (scenario == 85 || scenario == 86) assert(render_snapshot.first_fault == HC_RENDER_FAULT_SUBMISSION);
    if (scenario == 87) assert(render_snapshot.first_fault == HC_RENDER_FAULT_TIMEOUT);
    if (scenario == 90) assert(render_snapshot.first_fault == HC_RENDER_FAULT_DESCRIPTOR);
    if (scenario == 91) assert(render_snapshot.first_fault == HC_RENDER_FAULT_TIMER);
    assert(!hc_tx_admission_reserve() && !hc_led_transport_has_outstanding());
    assert(render_snapshot.free_count == HC_LED_DMA_BUFFER_COUNT);
    const unsigned before = queue_calls;
    wake_at((uint64_t)now_us + 10000000U);
    assert(queue_calls == before && !hc_tx_admission_allowed());
    hc_led_render_abort();
    assert(!timer_created && !bus && allocated == freed);
}
#endif
#endif

#if HC_DIAG_TEST_DYNAMIC_30FPS
/* Virtual-time test of the actual grant, Render scheduler and SPI/DMA path.
 * Control start/stop calls are exercised directly; no new fixture service. */
static void dynamic_scenario(void)
{
    assert(hc_led_render_prepare() == ESP_OK);
    service();
    int64_t deadline = -1;
    assert(!queue_calls && !hc_tx_admission_allowed());
    assert(!hc_tx_admission_grant_dynamic_test(&deadline) && deadline == -1);
    owner = &control_token;
    assert(hc_tx_admission_grant_dynamic_test(&deadline));
    assert(deadline == now_us + HC_DIAG_DYNAMIC_WINDOW_US);
    int64_t duplicate = -1;
    assert(!hc_tx_admission_grant_dynamic_test(&duplicate) && duplicate == -1);
    owner = &owner_token;
    service();
    assert(queue_calls == 1U && pending && hc_led_render_arm_wake());
    if (scenario == 96) {
        while (now_us < deadline) {
            uint64_t next = timer_due < (uint64_t)deadline ? timer_due : (uint64_t)deadline;
            const uint64_t dma_due = (uint64_t)(dynamic_queued_us + 27000);
            if (pending && dma_due < next) next = dma_due;
            assert(next > (uint64_t)now_us);
            if (pending && next >= dma_due) finish_dma();
            wake_at(next);
            assert(hc_led_render_arm_wake());
        }
        assert(!hc_tx_admission_allowed() && !hc_tx_admission_reserve());
        assert(queue_calls >= 1790U && queue_calls <= 1801U);
        revoke_fixture();
    } else if (scenario == 97) {
        /* Revoke while an outstanding descriptor is still owned by SPI. */
        wake_at((uint64_t)now_us + 25000U);
        revoke_fixture();
        service();
        assert(pending && render_snapshot.outstanding_count == 1U && queue_calls == 1U);
    } else {
        /* A timeout must not free a descriptor still owned by the driver. */
        wake_at((uint64_t)now_us + HC_LED_TX_TIMEOUT_US);
        assert(pending && render_snapshot.timeouts == 1U && render_snapshot.quarantine_count == 1U);
        assert(!hc_tx_admission_allowed() && !hc_tx_admission_reserve());
        revoke_fixture();
    }
    if (pending) {
        const uint64_t returned_at = (uint64_t)(dynamic_queued_us + 27000);
        if ((uint64_t)now_us < returned_at) now_us = (int64_t)returned_at;
        finish_dma();
    }
    service();
    assert(render_snapshot.submitted == queue_calls && render_snapshot.returned == queue_calls);
    assert(render_snapshot.completed == (scenario == 98 ? 0U : queue_calls));
    assert(!render_snapshot.scheduling_active && !render_snapshot.tx_permission);
    assert(render_snapshot.free_count == HC_LED_DMA_BUFFER_COUNT && !render_snapshot.ready_count &&
           !render_snapshot.outstanding_count && !render_snapshot.quarantine_count);
    assert(render_snapshot.max_outstanding == 1U);
    if (scenario != 98) assert(!render_snapshot.fault_count && !render_snapshot.tx_errors && !render_snapshot.timeouts);
    const unsigned before = queue_calls;
    wake_at((uint64_t)deadline + 1000000U);
    assert(queue_calls == before && !hc_tx_admission_allowed());
    owner = &control_token;
    assert(!hc_tx_admission_grant_dynamic_test(&duplicate));
    owner = &owner_token;
    hc_led_render_abort();
    assert(!timer_created && !bus && allocated == freed);
}
#endif

#if !HC_DIAG_TEST_HEADLESS_RENDER && !HC_DIAG_TEST_BLACK_FRAME_TX && !HC_DIAG_TEST_STATIC_DIRTY && !HC_DIAG_TEST_DYNAMIC_30FPS
static void production_request(hc_render_request_kind_t kind, uint64_t revision,
                               uint16_t id, int32_t parameter, bool mandatory)
{
    production_mailbox = (hc_render_state_t){
        .valid = true, .request_kind = kind, .request_revision = revision,
        .settings_revision = revision, .power_revision = 7, .activation_revision = id,
        .timestamp_us = now_us, .animation_id = id, .parameter = parameter,
        .brightness = 38, .mandatory = mandatory,
    };
}

static void production_scenario(void)
{
    assert(hc_led_render_prepare() == ESP_OK);
    service();
    production_request(HC_RENDER_REQUEST_USER, 1, 1, 4000, true);
    service();
    assert(!queue_calls && !render_snapshot.requested_valid); /* mailbox cannot grant TX */
    grant_fixture();
    service();
    assert(queue_calls == 1 && pending && !render_snapshot.confirmed_user.valid);
    if (scenario == 100) {
        emergency_fixture();
        service();
        finish_render();
        assert(!render_snapshot.confirmed_user.valid &&
               render_snapshot.mandatory_completion.result == HC_FRAME_INTERRUPTED);
        hc_led_render_abort();
        return;
    }
    finish_render();
    assert(render_snapshot.confirmed_user.valid && render_snapshot.confirmed_user.metadata.settings_revision == 1 &&
           render_snapshot.confirmed_user.metadata.parameter == 4000);
    render_ack = render_snapshot.mandatory_completion.frame_id;
    production_request(HC_RENDER_REQUEST_USER, 2, 2, 17, false);
    service(); /* consumes mandatory acknowledgement */
    service();
    assert(queue_calls == 2 && pending);
    assert(render_snapshot.confirmed_user.metadata.animation_id == 1);
    now_us += 25000;
    service(); /* may prepare next, must not overwrite confirmed pose */
    production_request(HC_RENDER_REQUEST_DRAIN, 3, 2, 17, false);
    service();
    assert(render_snapshot.drained_request_revision == 0 && queue_calls == 2 &&
           render_snapshot.ready_count == 0 && render_snapshot.outstanding_count == 1);
    now_us += 2000;
    finish_render();
    assert(render_snapshot.drained_request_revision == 3 && queue_calls == 2 &&
           render_snapshot.confirmed_user.metadata.animation_id == 2);
    production_request(HC_RENDER_REQUEST_OFF, 4, 2, 17, false);
    service();
    assert(queue_calls == 3 && pending && render_snapshot.confirmed_user.metadata.animation_id == 2);
    finish_render();
    production_request(HC_RENDER_REQUEST_BLACK, 5, 2, 17, true);
    service();
    assert(queue_calls == 4 && pending);
    const uint8_t *payload = pending->tx_buffer;
    for (size_t i = 0; i < HC_LED_ENCODED_DATA_BYTES; ++i) assert(payload[i] == 0x88U);
    finish_render();
    assert(render_snapshot.mandatory_completion.valid &&
           render_snapshot.mandatory_completion.metadata.kind == HC_FRAME_BLACK &&
           render_snapshot.mandatory_completion.metadata.request_revision == 5 &&
           render_snapshot.confirmed_user.metadata.animation_id == 2);
    revoke_fixture();
    hc_led_render_abort();
}
#if HC_ENABLE_FIRE_SIMULATION
static void production_fire_scenario(void)
{
    static uint8_t expected[HC_LED_DMA_BUFFER_BYTES];
    assert(hc_led_render_prepare()==ESP_OK);
    service();
    grant_fixture();
    production_request(HC_RENDER_REQUEST_USER,1,HC_ANIMATION_FIRE_SIMULATION,17,false);
    service();
    assert(pending && !render_snapshot.confirmed_user.valid);
    finish_render();
    assert(render_snapshot.confirmed_user.valid && render_snapshot.fire_stats_valid &&
           render_snapshot.frozen_frame_bytes==7992U);
    now_us+=800000;
    service(); /* long gap deliberately exceeds the simulation catch-up bound */
    assert(pending && render_snapshot.fire_steps==3 && render_snapshot.fire_dropped_steps==17);
    finish_render();
    uint64_t confirmed=render_snapshot.confirmed_user.frame_id;
    now_us+=33334;
    service();
    assert(pending && render_snapshot.confirmed_user.frame_id==confirmed);
    memcpy(expected,pending->tx_buffer,sizeof(expected));
    unsigned submitted=queue_calls;
    if (scenario==102) {
        emergency_fixture();
        service();
        finish_render();
        assert(render_snapshot.confirmed_user.frame_id==confirmed && queue_calls==submitted &&
               !render_snapshot.tx_permission);
        hc_led_render_abort();
        return;
    }
    now_us+=25000;
    service(); /* double mode may prepare a newer Fire frame */
    if (scenario==103) {
        /* Change the active runtime, but discard its unconfirmed frame.
         * The last successful Fire presentation must still be used by OFF. */
        production_request(HC_RENDER_REQUEST_USER,2,HC_ANIMATION_STATIC_WHITE,4000,false);
        service();
    }
    production_request(HC_RENDER_REQUEST_DRAIN,3,HC_ANIMATION_FIRE_SIMULATION,17,false);
    service();
    assert(render_snapshot.ready_count==0 && render_snapshot.outstanding_count==1);
    finish_render();
    assert(render_snapshot.drained_request_revision==3 && queue_calls==submitted &&
           render_snapshot.confirmed_user.metadata.animation_id==HC_ANIMATION_FIRE_SIMULATION &&
           render_snapshot.confirmed_user.frame_id!=confirmed);
    production_request(HC_RENDER_REQUEST_OFF,4,HC_ANIMATION_FIRE_SIMULATION,17,false);
    service();
    assert(pending && queue_calls==submitted+1U);
    /* At OFF blend progress zero, the encoded physical payload must be
     * byte-identical to the last authorized completed Fire frame. */
    assert(memcmp(expected,pending->tx_buffer,sizeof(expected))==0);
    finish_render();
    revoke_fixture();
    hc_led_render_abort();
}
#endif
#endif

int main(int argc, char **argv)
{
    assert(argc == 2);
    scenario = atoi(argv[1]);
    assert(hc_emergency_init());
    assert(!hc_emergency_init());
#if HC_DIAG_TEST_BLACK_FRAME_TX
    if (scenario >= 62 && scenario <= 78) {
        black_scenario();
        printf("PASS count=%u black scenario=%d\n", (unsigned)HC_LED_DMA_BUFFER_COUNT, scenario);
        return 0;
    }
#endif
#if HC_DIAG_TEST_HEADLESS_RENDER
    if (scenario >= 55 && scenario <= 61) {
        headless_scenario();
        printf("PASS count=%u headless scenario=%d\n", (unsigned)HC_LED_DMA_BUFFER_COUNT, scenario);
        return 0;
    }
#endif
#if HC_DIAG_TEST_STATIC_DIRTY
    if (scenario >= 79 && scenario <= 95) {
        static_scenario();
        printf("PASS count=%u static scenario=%d\n", (unsigned)HC_LED_DMA_BUFFER_COUNT, scenario);
        return 0;
    }
#endif
#if HC_DIAG_TEST_DYNAMIC_30FPS
    if (scenario >= 96 && scenario <= 98) {
        dynamic_scenario();
        printf("PASS count=%u dynamic scenario=%d\n", (unsigned)HC_LED_DMA_BUFFER_COUNT, scenario);
        return 0;
    }
#endif
#if !HC_DIAG_TEST_HEADLESS_RENDER && !HC_DIAG_TEST_BLACK_FRAME_TX && !HC_DIAG_TEST_STATIC_DIRTY && !HC_DIAG_TEST_DYNAMIC_30FPS
#if HC_ENABLE_FIRE_SIMULATION
    if (scenario>=101 && scenario<=103) {
        production_fire_scenario();
        printf("PASS count=%u stateful Fire scenario=%d\n",(unsigned)HC_LED_DMA_BUFFER_COUNT,scenario);
        return 0;
    }
#endif
    if (scenario == 99 || scenario == 100) {
        production_scenario();
        printf("PASS count=%u production scenario=%d\n", (unsigned)HC_LED_DMA_BUFFER_COUNT, scenario);
        return 0;
    }
#endif
    assert(scenario >= 0 && scenario < 55);
    if (scenario >= 39) {
        render_scenario();
        printf("PASS count=%u render scenario=%d\n", (unsigned)HC_LED_DMA_BUFFER_COUNT, scenario);
        return 0;
    }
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
