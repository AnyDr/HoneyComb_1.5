#include <limits.h>
#include <stddef.h>
#include <string.h>
#include "hc_ds18b20.h"
#include "temperature_sensor_config.h"

#if HC_TEMPERATURE_ENABLED
#include "board_config.h"
#include "driver/uart.h"
#include "esp_timer.h"

#define DS_UART UART_NUM_2
#define DS_TRANSFER_US HC_TEMPERATURE_TRANSFER_US
#define DS_CONVERSION_US HC_TEMPERATURE_CONVERSION_US
#define DS_SLOTS HC_TEMPERATURE_SLOTS

typedef enum {
    DS_ROM, DS_POWER, DS_INITIAL, DS_CONFIGURE, DS_VERIFY,
    DS_CONVERT, DS_BUSY, DS_WAIT, DS_READY, DS_SAMPLE,
} ds_stage_t;

typedef struct {
    bool active, prepared, tx_done;
    uint8_t tx[DS_SLOTS], rx[DS_SLOTS + 1U];
    unsigned length, sent, received;
    uint32_t baud;
    int64_t deadline_us, tx_done_us;
} ds_transfer_t;

typedef struct {
    bool owned, initialized, attached, busy;
    ds_stage_t stage;
    unsigned part, write_count, read_bits, offset;
    uint8_t command[5], data[9], th, tl;
    int64_t sampled_us, ready_us;
    ds_transfer_t transfer;
} ds_runtime_t;

static ds_runtime_t s_ds;

static int64_t ds_time(int64_t opportunity_us)
{
    int64_t actual_us = esp_timer_get_time();
    return actual_us > opportunity_us ? actual_us : opportunity_us;
}

static int64_t ds_after(int64_t now_us, int64_t interval_us)
{
    return now_us > INT64_MAX - interval_us ? INT64_MAX : now_us + interval_us;
}

static void ds_release(void)
{
    /* Output is disabled before gpio_set_direction clears the OD bit. */
    (void)gpio_set_direction(HC_GPIO_DS18B20_UART2, GPIO_MODE_INPUT);
    s_ds.attached = false;
}

static esp_err_t ds_attach(void)
{
    esp_err_t err = gpio_set_level(HC_GPIO_DS18B20_UART2, 1);
    const gpio_config_t configuration = {
        .pin_bit_mask = 1ULL << HC_GPIO_DS18B20_UART2,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    /* IDF gpio_config enables OD before output, unlike set_direction.
     * uart_set_pin's shared-IO matrix path does not clear OD. Do not call
     * set_direction after attachment: it would replace the UART matrix route. */
    if (err == ESP_OK) err = gpio_config(&configuration);
    if (err == ESP_OK) {
        err = uart_set_pin(DS_UART, HC_GPIO_DS18B20_UART2, HC_GPIO_DS18B20_UART2,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    gpio_io_config_t actual;
    if (err == ESP_OK) err = gpio_get_io_config(HC_GPIO_DS18B20_UART2, &actual);
    if (err == ESP_OK && (!actual.od || !actual.ie || !actual.oe)) {
        err = ESP_ERR_INVALID_STATE;
    }
    if (err != ESP_OK) ds_release();
    else s_ds.attached = true;
    return err;
}

esp_err_t hc_ds18b20_init(void)
{
    if (s_ds.initialized) return ESP_OK;
    if (!s_ds.owned && uart_is_driver_installed(DS_UART)) {
        ds_release();
        return ESP_ERR_INVALID_STATE;
    }
    ds_release();
    esp_err_t err = ESP_OK;
    if (!s_ds.owned) {
        err = uart_driver_install(DS_UART, 129, 0, 0, NULL, 0);
        if (err == ESP_OK) s_ds.owned = true;
    }
    /* Even recovery must establish physical idle before changing baud. */
    if (err == ESP_OK) err = uart_wait_tx_done(DS_UART, 0);
    const uart_config_t configuration = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (err == ESP_OK) err = uart_param_config(DS_UART, &configuration);
    if (err == ESP_OK) err = uart_set_rx_timeout(DS_UART, 2);
    if (err == ESP_OK) err = ds_attach();
    if (err != ESP_OK) ds_release();
    else s_ds.initialized = true;
    return err;
}

static uint8_t ds_crc(const uint8_t *data, unsigned count)
{
    uint8_t crc = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint8_t byte = data[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            bool feedback = (crc ^ byte) & 1U;
            crc >>= 1;
            if (feedback) crc ^= 0x8cU;
            byte >>= 1;
        }
    }
    return crc;
}

static bool ds_finish(int64_t now_us, esp_err_t error, hc_ds18b20_status_t status,
                       int16_t value, hc_ds18b20_result_t *result)
{
    *result = (hc_ds18b20_result_t){
        .error = error, .status = status, .temperature_q4 = value,
        .sampled_us = s_ds.sampled_us, .completed_us = ds_time(now_us),
    };
    s_ds.busy = false;
    s_ds.transfer.active = false;
    if (error != ESP_OK) ds_release();
    return true;
}

static void ds_transfer_start(int64_t now_us, uint32_t baud, unsigned length)
{
    s_ds.transfer = (ds_transfer_t){
        .active = true, .length = length, .baud = baud,
        .deadline_us = ds_after(ds_time(now_us), DS_TRANSFER_US),
    };
}

/* No waiting for bytes or FIFO space. Native tx_chars has an uncontended
 * portMAX_DELAY SDK mutex under the exclusive owner contract. wait_tx_done(0)
 * checks physical FIFO/FSM idle and includes IDF's fixed 2 us register guard.
 * read_bytes(0) is bounded by the 17-byte request and runs on the ISR core. */
static esp_err_t ds_transfer_service(int64_t now_us)
{
    ds_transfer_t *transfer = &s_ds.transfer;
    if (now_us >= transfer->deadline_us) return ESP_ERR_TIMEOUT;
    if (!transfer->prepared) {
        esp_err_t err = uart_wait_tx_done(DS_UART, 0);
        if (err == ESP_ERR_TIMEOUT) return ESP_ERR_NOT_FINISHED;
        if (err != ESP_OK) return err;
        if (!s_ds.attached && (err = ds_attach()) != ESP_OK) return err;
        if (!gpio_get_level(HC_GPIO_DS18B20_UART2)) return ESP_ERR_INVALID_STATE;
        /* TX is physically idle; flush resets both SDK ring and hardware FIFO.
         * Their fixed capacities bound the SDK drain, with no producer on DATA.
         * Late bytes from an aborted phase cannot become the next response. */
        err = uart_flush_input(DS_UART);
        if (err == ESP_OK) err = uart_set_baudrate(DS_UART, transfer->baud);
        if (err != ESP_OK) return err;
        transfer->prepared = true;
    }
    if (ds_time(now_us) >= transfer->deadline_us) return ESP_ERR_TIMEOUT;
    if (transfer->sent < transfer->length) {
        unsigned remaining = transfer->length - transfer->sent;
        int sent = uart_tx_chars(DS_UART, (const char *)transfer->tx + transfer->sent,
                                 remaining);
        if (sent < 0 || (unsigned)sent > remaining) return ESP_FAIL;
        transfer->sent += (unsigned)sent;
    }
    if (transfer->sent == transfer->length && !transfer->tx_done) {
        esp_err_t err = uart_wait_tx_done(DS_UART, 0);
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) return err;
        if (err == ESP_OK) {
            transfer->tx_done = true;
            transfer->tx_done_us = ds_time(now_us);
        }
    }
    unsigned space = transfer->length + 1U - transfer->received;
    int received = uart_read_bytes(DS_UART, transfer->rx + transfer->received, space, 0);
    if (received < 0 || (unsigned)received > space) return ESP_FAIL;
    transfer->received += (unsigned)received;
    if (ds_time(now_us) >= transfer->deadline_us) return ESP_ERR_TIMEOUT;
    if (transfer->received > transfer->sent) return ESP_ERR_INVALID_RESPONSE;
    if (!transfer->tx_done || transfer->received < transfer->length) {
        return ESP_ERR_NOT_FINISHED;
    }
    if (!gpio_get_level(HC_GPIO_DS18B20_UART2)) return ESP_ERR_INVALID_STATE;
    transfer->active = false;
    return ESP_OK;
}

static void ds_transaction(ds_stage_t stage)
{
    s_ds.stage = stage;
    s_ds.part = 0;
    s_ds.offset = 0;
    s_ds.write_count = 2;
    s_ds.read_bits = 0;
    memset(s_ds.data, 0, sizeof(s_ds.data));
    s_ds.command[0] = 0xcc; /* One confirmed device, Skip ROM. */
    switch (stage) {
    case DS_ROM:
        s_ds.command[0] = 0x33; s_ds.write_count = 1; s_ds.read_bits = 64; break;
    case DS_POWER: s_ds.command[1] = 0xb4; s_ds.read_bits = 1; break;
    case DS_INITIAL:
    case DS_VERIFY:
    case DS_SAMPLE: s_ds.command[1] = 0xbe; s_ds.read_bits = 72; break;
    case DS_CONFIGURE:
        s_ds.command[1] = 0x4e; s_ds.command[2] = s_ds.th;
        s_ds.command[3] = s_ds.tl; s_ds.command[4] = 0x7f;
        s_ds.write_count = 5; break;
    case DS_CONVERT: s_ds.command[1] = 0x44; break;
    case DS_BUSY:
    case DS_READY:
        s_ds.part = 2; s_ds.write_count = 0; s_ds.read_bits = 1; break;
    default: break;
    }
}

esp_err_t hc_ds18b20_start(int64_t now_us)
{
    if (now_us < 0) return ESP_ERR_INVALID_ARG;
    if (!s_ds.initialized || s_ds.busy) return ESP_ERR_INVALID_STATE;
    s_ds.busy = true;
    s_ds.sampled_us = 0;
    s_ds.transfer.active = false;
    ds_transaction(DS_ROM);
    return ESP_OK;
}

static void ds_next_transfer(int64_t now_us)
{
    if (s_ds.part == 0) {
        ds_transfer_start(now_us, 9600, 1);
        s_ds.transfer.tx[0] = 0xf0;
    } else {
        unsigned remaining = s_ds.part == 1 ? s_ds.write_count * 8U - s_ds.offset
                                           : s_ds.read_bits - s_ds.offset;
        unsigned count = remaining > DS_SLOTS ? DS_SLOTS : remaining;
        ds_transfer_start(now_us, 115200, count);
        for (unsigned i = 0; i < count; ++i) {
            unsigned bit = s_ds.offset + i;
            bool one = s_ds.part == 2 || (s_ds.command[bit / 8U] & (1U << (bit % 8U)));
            s_ds.transfer.tx[i] = one ? 0xff : 0x00;
        }
    }
}

bool hc_ds18b20_service(int64_t now_us, hc_ds18b20_result_t *out_result)
{
    if (now_us < 0 || !out_result || !s_ds.busy) return false;
    now_us = ds_time(now_us);
    if (s_ds.stage == DS_WAIT) {
        if (now_us < s_ds.ready_us) return false;
        ds_transaction(DS_READY);
    }
    if (!s_ds.transfer.active) ds_next_transfer(now_us);
    esp_err_t err = ds_transfer_service(now_us);
    if (err == ESP_ERR_NOT_FINISHED) return false;
    if (err != ESP_OK) {
        return ds_finish(now_us, err, err == ESP_ERR_INVALID_STATE
            ? HC_DS18B20_STUCK_LOW : HC_DS18B20_TRANSPORT, 0, out_result);
    }
    const ds_transfer_t *transfer = &s_ds.transfer;
    if (s_ds.part == 0) {
        uint8_t presence = transfer->rx[0];
        if (presence == 0xf0) {
            return ds_finish(now_us, ESP_ERR_NOT_FOUND, HC_DS18B20_MISSING, 0, out_result);
        }
        if (presence != 0x80 && presence != 0x90 && presence != 0xc0 &&
            presence != 0xd0 && presence != 0xe0) {
            return ds_finish(now_us, ESP_ERR_INVALID_RESPONSE, HC_DS18B20_RESPONSE, 0, out_result);
        }
        s_ds.part = 1;
        return false;
    }
    for (unsigned i = 0; i < transfer->length; ++i) {
        uint8_t received = transfer->rx[i];
        if (s_ds.part == 1) {
            if (received != transfer->tx[i]) {
                return ds_finish(now_us, ESP_ERR_INVALID_RESPONSE, HC_DS18B20_RESPONSE, 0, out_result);
            }
        } else {
            /* Native UART 1-Wire encoding: only all-high samples mean one.
             * Sensor assertion/release timing can straddle UART sample points;
             * ROM/scratchpad CRC validates the reconstructed bytes. */
            unsigned bit = s_ds.offset + i;
            if (received == 0xff) s_ds.data[bit / 8U] |= 1U << (bit % 8U);
        }
    }
    s_ds.offset += transfer->length;
    unsigned limit = s_ds.part == 1 ? s_ds.write_count * 8U : s_ds.read_bits;
    if (s_ds.offset < limit) return false;
    if (s_ds.part == 1 && s_ds.read_bits) {
        s_ds.part = 2; s_ds.offset = 0; return false;
    }
    switch (s_ds.stage) {
    case DS_ROM:
        if (ds_crc(s_ds.data, 7) != s_ds.data[7]) {
            return ds_finish(now_us, ESP_ERR_INVALID_CRC, HC_DS18B20_CRC, 0, out_result);
        }
        if (s_ds.data[0] != 0x28) {
            return ds_finish(now_us, ESP_ERR_NOT_SUPPORTED, HC_DS18B20_ROM, 0, out_result);
        }
        ds_transaction(DS_POWER); break;
    case DS_POWER:
        if (s_ds.data[0] != 1) {
            return ds_finish(now_us, ESP_ERR_NOT_SUPPORTED, HC_DS18B20_PARASITE_POWER, 0, out_result);
        }
        ds_transaction(DS_INITIAL); break;
    case DS_INITIAL:
    case DS_VERIFY:
    case DS_SAMPLE: {
        if (ds_crc(s_ds.data, 8) != s_ds.data[8]) {
            return ds_finish(now_us, ESP_ERR_INVALID_CRC, HC_DS18B20_CRC, 0, out_result);
        }
        if (s_ds.stage == DS_INITIAL) {
            /* Never publish the power-on scratchpad, including its 85 C value. */
            s_ds.th = s_ds.data[2]; s_ds.tl = s_ds.data[3];
            ds_transaction(DS_CONFIGURE); break;
        }
        if (s_ds.data[4] != 0x7f || s_ds.data[2] != s_ds.th || s_ds.data[3] != s_ds.tl) {
            return ds_finish(now_us, ESP_ERR_INVALID_RESPONSE, HC_DS18B20_RESOLUTION, 0, out_result);
        }
        if (s_ds.stage == DS_VERIFY) { ds_transaction(DS_CONVERT); break; }
        int32_t raw = (int32_t)s_ds.data[0] | ((int32_t)s_ds.data[1] << 8);
        if (raw & 0x8000) raw -= 0x10000;
        if (raw < -55 * 16 || raw > 125 * 16) {
            return ds_finish(now_us, ESP_ERR_INVALID_RESPONSE, HC_DS18B20_RANGE, 0, out_result);
        }
        return ds_finish(now_us, ESP_OK, HC_DS18B20_OK, (int16_t)raw, out_result);
    }
    case DS_CONFIGURE: ds_transaction(DS_VERIFY); break;
    case DS_CONVERT:
        /* Conservative acquisition time: observed physical completion, not
         * FIFO enqueue or a requested service time. All conversion waits
         * and freshness decisions derive from this retained timestamp. */
        s_ds.sampled_us = transfer->tx_done_us;
        s_ds.ready_us = ds_after(s_ds.sampled_us, DS_CONVERSION_US);
        ds_transaction(DS_BUSY); break;
    case DS_BUSY:
        if (s_ds.data[0] != 0 || now_us >= s_ds.ready_us) {
            return ds_finish(now_us, ESP_ERR_INVALID_RESPONSE, HC_DS18B20_CONVERSION, 0, out_result);
        }
        s_ds.stage = DS_WAIT; break;
    case DS_READY:
        if (s_ds.data[0] != 1) {
            return ds_finish(now_us, ESP_ERR_TIMEOUT, HC_DS18B20_CONVERSION, 0, out_result);
        }
        ds_transaction(DS_SAMPLE); break;
    default:
        return ds_finish(now_us, ESP_ERR_INVALID_STATE, HC_DS18B20_RESPONSE, 0, out_result);
    }
    return false;
}
#endif
