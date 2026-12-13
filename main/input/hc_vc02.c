#include <stdbool.h>
#include <string.h>
#include "hc_vc02.h"
#include "hc_commands.h"
#include "board_config.h"
#include "esp_timer.h"
#include "driver/uart.h"
#include "esp_log.h"

#define VC02_UART UART_NUM_1
#define VC02_RX_BYTES 512
#define VC02_EVENTS 8U
#define VC02_BYTES_PER_SERVICE 32U
#define VC02_LOG_INTERVAL_US 1000000LL

static const char *TAG = "VC02";
static bool s_attempted, s_owned, s_initialized;
static QueueHandle_t s_events;
static uint8_t s_frame[5];
static unsigned s_length;
static bool s_recovery_reported, s_action_reported;
static int64_t s_recovery_report_us, s_action_report_us;
static hc_vc02_metrics_t s_metrics;
static bool s_epoch_valid;
static uint32_t s_generation, s_identifier;
static uint64_t s_epoch;

static void increment(uint32_t *value) { if (*value != UINT32_MAX) ++*value; }

static bool report_due(bool *reported, int64_t *previous_us, int64_t now_us)
{
    if (*reported && (now_us < *previous_us ||
        now_us - *previous_us < VC02_LOG_INTERVAL_US)) return false;
    *reported = true;
    *previous_us = now_us;
    return true;
}

static esp_err_t disable_voice(const char *operation, esp_err_t error)
{
    s_initialized = false;
    s_metrics.available = false;
    s_metrics.last_error = error;
    s_length = 0;
    ESP_LOGW(TAG, "%s failed: %s; voice disabled", operation, esp_err_to_name(error));
    if (s_owned) {
        esp_err_t cleanup = uart_driver_delete(VC02_UART);
        s_owned = uart_is_driver_installed(VC02_UART);
        if (cleanup != ESP_OK) {
            ESP_LOGW(TAG, "UART1 cleanup failed: %s", esp_err_to_name(cleanup));
        }
    }
    s_events = NULL;
    return error;
}

esp_err_t hc_vc02_init(void)
{
    if (s_initialized) return ESP_OK;
    if (s_attempted) return ESP_ERR_INVALID_STATE;
    s_attempted = true;
    if (uart_is_driver_installed(VC02_UART)) {
        return disable_voice("UART1 ownership", ESP_ERR_INVALID_STATE);
    }
    esp_err_t err = uart_driver_install(VC02_UART, VC02_RX_BYTES, 0,
                                        VC02_EVENTS, &s_events, 0);
    if (err != ESP_OK) return disable_voice("UART1 install", err);
    s_owned = true;
    const gpio_config_t input = {
        .pin_bit_mask = 1ULL << HC_GPIO_VC02_UART1_RX,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&input);
    const uart_config_t config = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (err == ESP_OK) err = uart_param_config(VC02_UART, &config);
    if (err == ESP_OK) {
        err = uart_set_pin(VC02_UART, UART_PIN_NO_CHANGE, HC_GPIO_VC02_UART1_RX,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (err == ESP_OK) err = uart_set_rx_timeout(VC02_UART, 2);
    if (err != ESP_OK) return disable_voice("UART1 configuration", err);
    s_initialized = true;
    s_metrics.available = true;
    ESP_LOGI(TAG, "UART1 RX GPIO%d; 115200 8N1; TX unused",
             HC_GPIO_VC02_UART1_RX);
    return ESP_OK;
}

static void recover_rx(int64_t now_us, bool report_error)
{
    s_length = 0;
    increment(&s_metrics.flushes);
    /* IDF 5.5.1 flush pauses RX IRQs and drains the fixed ring plus one stash.
     * Explicit disable keeps them paused through queue reset. Its SDK RX mutex
     * is uncontended: this task is the sole reader on the UART ISR core. */
    esp_err_t err = uart_disable_rx_intr(VC02_UART);
    if (err == ESP_OK) err = uart_flush_input(VC02_UART);
    if (err == ESP_OK && xQueueReset(s_events) != pdPASS) err = ESP_FAIL;
    if (err == ESP_OK) err = uart_enable_rx_intr(VC02_UART);
    if (err != ESP_OK) {
        (void)disable_voice("UART1 recovery", err);
        return;
    }
    if (report_error && report_due(&s_recovery_reported, &s_recovery_report_us, now_us)) {
        ESP_LOGW(TAG, "UART1 RX desynchronized; pending input discarded");
    }
}

static bool poll_events(unsigned *processed, int64_t now_us)
{
    /* Saturation is observable; SDK event loss without this observation is not. */
    if (uxQueueMessagesWaiting(s_events) >= VC02_EVENTS) {
        increment(&s_metrics.uart_errors);
        recover_rx(now_us, true);
        return false;
    }
    for (; *processed < VC02_EVENTS; ++*processed) {
        uart_event_t event;
        if (xQueueReceive(s_events, &event, 0) != pdTRUE) return true;
        switch (event.type) {
        case UART_FIFO_OVF:
        case UART_BUFFER_FULL:
        case UART_FRAME_ERR:
        case UART_PARITY_ERR:
        case UART_BREAK:
            increment(&s_metrics.uart_errors);
            recover_rx(now_us, true);
            return false;
        default:
            break;
        }
    }
    return uxQueueMessagesWaiting(s_events) == 0;
}

/* No read-modify-write or sound on ingress: Control resolves all relative
 * operations at execution, and ACCEPTED is not execution feedback. */
static void dispatch_id(uint8_t id, int64_t received_us)
{
    if (id == 0x01) return; /* Wake is not a command. */
    hc_command_t c = {.source = HC_COMMAND_SOURCE_VC02,
        .origin = HC_COMMAND_ORIGIN_MANUAL, .timestamp_us = received_us,
        .emergency_generation = s_generation, .admission_epoch = s_epoch};
    switch (id) {
    case 0x10: c.operation = HC_COMMAND_OP_POWER_ON; break;
    case 0x11: c.operation = HC_COMMAND_OP_POWER_OFF; break;
    case 0x20: c.operation = HC_COMMAND_OP_NEXT_ANIMATION; break;
    case 0x21: c.operation = HC_COMMAND_OP_PREVIOUS_ANIMATION; break;
    case 0x30: case 0x31: case 0x33: case 0x34:
        c.operation = HC_COMMAND_OP_STEP_BRIGHTNESS;
        c.args.raw = id == 0x30 ? 1 : id == 0x31 ? 2 : id == 0x33 ? -1 : -2;
        break;
    case 0x32: case 0x35:
        c.operation = HC_COMMAND_OP_SET_BRIGHTNESS;
        c.args.raw = id == 0x32 ? 255 : 0;
        break;
    case 0x40: case 0x41: case 0x43: case 0x44:
        c.operation = HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER;
        c.args.raw = id == 0x40 ? 1 : id == 0x41 ? 2 : id == 0x43 ? -1 : -2;
        break;
    case 0x42: case 0x45:
        c.operation = HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT;
        c.args.limit = id == 0x42 ? HC_COMMAND_LIMIT_MAX : HC_COMMAND_LIMIT_MIN;
        break;
    default:
        if (id < 0x50 || id > 0x5e) {
            increment(&s_metrics.unknown_frames);
            return;
        }
        c.operation = HC_COMMAND_OP_SELECT_ANIMATION;
        c.args.animation_id = (uint16_t)(id - 0x50U + 1U);
        break;
    }
    if (s_identifier == UINT32_MAX) {
        (void)disable_voice("Local command identifier exhausted", ESP_ERR_INVALID_STATE);
        return;
    }
    c.identifier = ++s_identifier;
    s_metrics.last_admission = hc_commands_submit(&c);
    s_metrics.last_command_valid = true;
    s_metrics.last_id = id;
    s_metrics.last_identifier = c.identifier;
    if (s_metrics.last_admission == HC_COMMAND_RESULT_ACCEPTED)
        increment(&s_metrics.accepted);
    else increment(&s_metrics.rejected);
    if (report_due(&s_action_reported, &s_action_report_us, received_us))
        ESP_LOGI(TAG, "Command 0x%02x admission=%u id=%lu", (unsigned)id,
                 (unsigned)s_metrics.last_admission, (unsigned long)c.identifier);
}

static bool frame_valid(void)
{
    return s_frame[0] == 0xa5 && s_frame[1] == 0x01 &&
           s_frame[3] == (uint8_t)(s_frame[2] ^ 0xffU) && s_frame[4] == 0x5a;
}

static void resynchronize(void)
{
    for (unsigned i = 1; i < sizeof(s_frame); ++i) {
        if (s_frame[i] == 0xa5) {
            s_length = sizeof(s_frame) - i;
            memmove(s_frame, s_frame + i, s_length);
            return;
        }
    }
    s_length = 0;
}

void hc_vc02_service(int64_t now_us, uint32_t generation, uint64_t epoch)
{
    if (!s_initialized || now_us < 0) return;
    /* Flush once on boot and on every new emergency epoch. No frame from
     * this service is admitted; the next valid receipt represents new intent. */
    if (!s_epoch_valid || epoch != s_epoch) {
        recover_rx(now_us, false);
        s_generation = generation;
        s_epoch = epoch;
        s_epoch_valid = s_initialized;
        return;
    }
    unsigned events = 0;
    if (!poll_events(&events, now_us)) return;
    for (unsigned bytes = 0; bytes <= VC02_BYTES_PER_SERVICE; ++bytes) {
        if (s_length == sizeof(s_frame)) {
            if (frame_valid()) {
                /* Errors delivered while reading take precedence. If the event
                 * budget is spent, retain this candidate until the next call. */
                if (!poll_events(&events, now_us)) return;
                uint8_t id = s_frame[2];
                s_length = 0;
                const int64_t received_us = esp_timer_get_time();
                increment(&s_metrics.valid_frames);
                s_metrics.last_frame_us = received_us;
                s_metrics.frame_seen = true;
                dispatch_id(id, received_us);
                return;
            }
            increment(&s_metrics.invalid_frames);
            resynchronize();
        }
        if (bytes == VC02_BYTES_PER_SERVICE) return;
        uint8_t byte;
        int received = uart_read_bytes(VC02_UART, &byte, 1, 0);
        if (received < 0 || received > 1) {
            (void)disable_voice("UART1 read", ESP_FAIL);
            return;
        }
        if (!received) return;
        if (!s_length && byte != 0xa5) continue;
        s_frame[s_length++] = byte;
    }
}

void hc_vc02_get_metrics(hc_vc02_metrics_t *copy)
{
    if (copy) *copy = s_metrics; /* HC_Input only. */
}
