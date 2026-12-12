"""Targeted host regression of migrated DS18B20 driver and temperature owner.

Run: python -B verification/test_temperature_sensor.py --cc gcc
Scripted UART responses; no physical bus, ADC or protective qualification.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

from test_transport import HEADERS

UART_HEADER = """#pragma once
#include <stddef.h>
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#define UART_NUM_2 2
#define UART_PIN_NO_CHANGE (-1)
#define UART_DATA_8_BITS 3
#define UART_PARITY_DISABLE 0
#define UART_STOP_BITS_1 1
#define UART_HW_FLOWCTRL_DISABLE 0
#define UART_SCLK_DEFAULT 0
typedef struct { int baud_rate, data_bits, parity, stop_bits, flow_ctrl, source_clk; } uart_config_t;
bool uart_is_driver_installed(int port);
esp_err_t uart_driver_install(int port, int rx, int tx, int queue, void *handle, int flags);
esp_err_t uart_wait_tx_done(int port, TickType_t wait);
esp_err_t uart_param_config(int port, const uart_config_t *cfg);
esp_err_t uart_set_rx_timeout(int port, int timeout);
esp_err_t uart_set_pin(int port, int tx, int rx, int rts, int cts);
esp_err_t uart_flush_input(int port);
esp_err_t uart_set_baudrate(int port, uint32_t baud);
int uart_tx_chars(int port, const char *data, uint32_t length);
int uart_read_bytes(int port, void *data, uint32_t length, TickType_t wait);
"""
GPIO_EXTENSION = """
#include <stdbool.h>
#include "esp_err.h"
#define GPIO_MODE_INPUT 1
#define GPIO_MODE_INPUT_OUTPUT_OD 7
#define GPIO_PULLUP_DISABLE 0
#define GPIO_PULLDOWN_DISABLE 0
#define GPIO_INTR_DISABLE 0
typedef struct { uint64_t pin_bit_mask; int mode, pull_up_en, pull_down_en, intr_type; } gpio_config_t;
typedef struct { bool od, ie, oe; } gpio_io_config_t;
esp_err_t gpio_set_direction(int pin, int mode);
esp_err_t gpio_set_level(int pin, uint32_t level);
esp_err_t gpio_config(const gpio_config_t *cfg);
esp_err_t gpio_get_io_config(int pin, gpio_io_config_t *cfg);
int gpio_get_level(int pin);
"""

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hc_temperature_sensor.h"
#include "temperature_sensor_config.h"
#include "hc_telemetry_policy.h"
#include "driver/uart.h"

static int64_t now = 1000, tx_done_at, convert_observed;
static bool installed, attached, pending, pending_convert, suppress_rx, stuck_low;
static unsigned installs, transfers, step_count, step_index;
static uint32_t baud;
typedef struct {
    uint32_t baud;
    unsigned len;
    uint8_t tx[16], rx[16];
    bool convert, ready;
} step_t;
static step_t steps[64];

int64_t esp_timer_get_time(void) { return now; }
const char *esp_err_to_name(esp_err_t err) { (void)err; return "mock"; }
void mock_log(const char *tag, const char *fmt, ...) { (void)tag; (void)fmt; }
esp_err_t gpio_set_direction(int pin, int mode)
{
    assert(pin == 23 && mode == GPIO_MODE_INPUT); attached = false; return ESP_OK;
}
esp_err_t gpio_set_level(int pin, uint32_t level)
{
    assert(pin == 23 && level == 1); return ESP_OK;
}
esp_err_t gpio_config(const gpio_config_t *cfg)
{
    assert(cfg->pin_bit_mask == (UINT64_C(1) << 23) && cfg->mode == GPIO_MODE_INPUT_OUTPUT_OD);
    assert(!cfg->pull_up_en && !cfg->pull_down_en && !cfg->intr_type);
    attached = true; return ESP_OK;
}
esp_err_t gpio_get_io_config(int pin, gpio_io_config_t *cfg)
{
    assert(pin == 23); *cfg = (gpio_io_config_t){attached, true, attached}; return ESP_OK;
}
int gpio_get_level(int pin) { assert(pin == 23); return !stuck_low; }
bool uart_is_driver_installed(int port) { assert(port == 2); return installed; }
esp_err_t uart_driver_install(int port, int rx, int tx, int queue, void *handle, int flags)
{
    assert(port == 2 && rx == 129 && !tx && !queue && !handle && !flags && !installed);
    installed = true; ++installs; return ESP_OK;
}
esp_err_t uart_wait_tx_done(int port, TickType_t wait)
{
    assert(port == 2 && installed && !wait);
    if (pending && now < tx_done_at) return ESP_ERR_TIMEOUT;
    if (pending && pending_convert && !convert_observed) convert_observed = now;
    return ESP_OK;
}
esp_err_t uart_param_config(int port, const uart_config_t *cfg)
{
    assert(port == 2 && cfg->baud_rate == 9600 && cfg->data_bits == UART_DATA_8_BITS &&
           cfg->parity == UART_PARITY_DISABLE && cfg->stop_bits == UART_STOP_BITS_1 &&
           cfg->flow_ctrl == UART_HW_FLOWCTRL_DISABLE);
    baud = cfg->baud_rate; return ESP_OK;
}
esp_err_t uart_set_rx_timeout(int port, int timeout) { assert(port == 2 && timeout == 2); return ESP_OK; }
esp_err_t uart_set_pin(int port, int tx, int rx, int rts, int cts)
{
    assert(port == 2 && tx == 23 && rx == 23 && rts == -1 && cts == -1 && attached); return ESP_OK;
}
esp_err_t uart_flush_input(int port)
{
    assert(port == 2 && (!pending || now >= tx_done_at)); pending = false; return ESP_OK;
}
esp_err_t uart_set_baudrate(int port, uint32_t value)
{
    assert(port == 2 && !pending && (value == 9600 || value == 115200)); baud = value; return ESP_OK;
}
int uart_tx_chars(int port, const char *data, uint32_t length)
{
    assert(port == 2 && attached && !pending && step_index < step_count);
    const step_t *s = &steps[step_index++];
    assert(s->baud == baud && s->len == length && !memcmp(data, s->tx, length));
    if (s->ready) assert(convert_observed > 0 && now - convert_observed >= 750000);
    ++transfers; pending = true; pending_convert = s->convert; tx_done_at = now + 2000; return (int)length;
}
int uart_read_bytes(int port, void *data, uint32_t length, TickType_t wait)
{
    assert(port == 2 && !wait && length <= 17U);
    if (!pending || now < tx_done_at || suppress_rx) return 0;
    const step_t *s = &steps[step_index - 1];
    assert(length >= s->len);
    memcpy(data, s->rx, s->len); pending = false; return (int)s->len;
}

#if HC_TEMPERATURE_ENABLED
static step_t *add(uint32_t speed, unsigned n)
{
    assert(step_count < sizeof steps / sizeof steps[0] && n <= 16);
    step_t *s = &steps[step_count++]; *s = (step_t){.baud = speed, .len = n}; return s;
}
static void reset(uint8_t presence)
{
    step_t *s = add(9600, 1); s->tx[0] = 0xf0; s->rx[0] = presence;
}
static void slots(const uint8_t *bytes, unsigned bits, bool read)
{
    for (unsigned off = 0; off < bits;) {
        unsigned n = bits - off > 16U ? 16U : bits - off;
        step_t *s = add(115200, n);
        for (unsigned i = 0; i < n; ++i, ++off) {
            uint8_t value = bytes[off / 8U] & (1U << (off % 8U)) ? 0xff : 0x00;
            s->tx[i] = read ? 0xff : value;
            s->rx[i] = value;
        }
    }
}
static void command(const uint8_t *bytes, unsigned n)
{
    reset(0xe0); slots(bytes, n * 8U, false);
}
static void cycle_script(const uint8_t *sample)
{
    static const uint8_t rom[8] = {0x28,1,2,3,4,5,6,0x9e};
    static const uint8_t initial[9] = {0x50,5,0x4b,0x46,0x7f,0xff,0x0c,0x10,0x1c};
    step_count = step_index = 0; convert_observed = 0;
    command((uint8_t[]){0x33}, 1); slots(rom, 64, true);
    command((uint8_t[]){0xcc,0xb4}, 2); slots((uint8_t[]){1}, 1, true);
    command((uint8_t[]){0xcc,0xbe}, 2); slots(initial, 72, true);
    command((uint8_t[]){0xcc,0x4e,0x4b,0x46,0x7f}, 5);
    command((uint8_t[]){0xcc,0xbe}, 2); slots(initial, 72, true);
    command((uint8_t[]){0xcc,0x44}, 2); steps[step_count - 1].convert = true;
    slots((uint8_t[]){0}, 1, true);
    slots((uint8_t[]){1}, 1, true); steps[step_count - 1].ready = true;
    command((uint8_t[]){0xcc,0xbe}, 2); slots(sample, 72, true);
}
static void acquire(hc_temperature_channel_t *c)
{
    const uint64_t old_seq = c->latest_attempt.sequence;
    const unsigned before = transfers;
    assert(hc_temperature_sensor_service(c) && c->acquiring && transfers == before);
    for (unsigned i = 0; c->acquiring && i < 500U; ++i) {
        now += 10000;
        const unsigned prev = transfers;
        hc_temperature_sensor_service(c);
        assert(transfers <= prev + 1U);
        if (c->acquiring) assert(c->latest_attempt.sequence == old_seq);
    }
    assert(!c->acquiring && c->latest_attempt.available && c->latest_attempt.sequence == old_seq + 1U);
    assert(c->latest_attempt.completed_us == now);
    assert(step_index == step_count);
}
static void next(hc_temperature_channel_t *c)
{
    const int64_t due = c->latest_attempt.valid ?
        c->latest_attempt.started_us + HC_TEMPERATURE_NORMAL_INTERVAL_US :
        c->latest_attempt.completed_us + HC_TEMPERATURE_RETRY_INTERVAL_US;
    assert(due >= now);
    now = due - 1;
    const unsigned before = transfers;
    assert(!hc_temperature_sensor_service(c) && transfers == before);
    now = due;
    acquire(c);
}
#endif

int main(int argc, char **argv)
{
    assert(argc == 2);
    int scenario = atoi(argv[1]);
    hc_temperature_channel_t c = {0};
    hc_temperature_sensor_init(&c);
    assert(!transfers && !c.latest_attempt.available);
#if HC_TEMPERATURE_ENABLED
    assert(c.enabled && c.initialized && installs == 1 && attached);
    const uint8_t negative[9] = {0x5e,0xff,0x4b,0x46,0x7f,0xff,0x0c,0x10,0x6a};
    const uint8_t actual85[9] = {0x50,5,0x4b,0x46,0x7f,0xff,0x0c,0x10,0x1c};
    if (scenario == 0) {
        cycle_script(negative); acquire(&c);
        assert(c.latest_attempt.valid && c.latest_attempt.temperature_q4 == -162 &&
               c.latest_attempt.sampled_us == convert_observed && c.latest_attempt.sampled_valid);
        assert(c.latest_attempt.completed_us - c.latest_attempt.sampled_us >= 750000);
        uint8_t bad[9]; memcpy(bad, negative, sizeof bad); bad[8] ^= 1U;
        cycle_script(bad); next(&c);
        assert(!c.latest_attempt.valid && c.latest_attempt.sensor_status == HC_DS18B20_CRC &&
               c.last_success.sequence == 1U && c.last_success.temperature_q4 == -162 && !attached);
        cycle_script(actual85); next(&c);
        assert(c.latest_attempt.valid && c.latest_attempt.temperature_q4 == 1360 &&
               c.last_success.sequence == 3U && installs == 1U && attached);
    } else if (scenario == 5) {
        hc_sensor_quality_t q = hc_temperature_quality(&c, 0, now);
        assert(q.initial_grace && !q.valid && !q.overdue);
        q = hc_temperature_quality(&c, 0, HC_TEMPERATURE_INITIAL_GRACE_US);
        assert(!q.initial_grace && q.overdue);
        cycle_script(negative); acquire(&c);
        const int64_t sampled = c.latest_attempt.sampled_us;
        assert(now - c.latest_attempt.started_us > HC_TEMPERATURE_FAST_INTERVAL_US);
        c.acceleration_requested = true;
        cycle_script(negative); acquire(&c); /* No parallel conversion or catch-up. */
        assert(c.mode == HC_ACQUISITION_ACCELERATED && c.latest_attempt.sampled_us > sampled);
        q = hc_temperature_quality(&c, 0, c.latest_attempt.sampled_us + HC_TEMPERATURE_CACHE_MAX_AGE_US);
        assert(q.valid && !q.fresh && q.overdue && !q.usable);
        step_count = step_index = 0; reset(0xf0); acquire(&c);
        assert(c.mode == HC_ACQUISITION_RETRY && c.last_success.sequence == 2);
        q = hc_temperature_quality(&c, 0, now);
        assert(!q.valid && !q.usable && q.health == HC_SENSOR_ACQUISITION_FAILED);
        cycle_script(negative); next(&c);
        assert(c.mode == HC_ACQUISITION_ACCELERATED && c.latest_attempt.valid);
        c.acceleration_requested = false;
        assert(hc_temperature_sensor_service(&c) && !c.acquiring && c.mode == HC_ACQUISITION_NORMAL);
        assert(!hc_temperature_sensor_service(&c));
    } else {
        if (scenario == 1) reset(0xf0);
        else if (scenario == 2) { reset(0xe0); suppress_rx = true; }
        else { assert(scenario == 3); stuck_low = true; }
        acquire(&c);
        assert(!c.latest_attempt.valid && !c.last_success.available && !attached);
        assert(c.latest_attempt.sensor_status == (scenario == 1 ? HC_DS18B20_MISSING :
               scenario == 2 ? HC_DS18B20_TRANSPORT : HC_DS18B20_STUCK_LOW));
        if (scenario == 2) assert(c.latest_attempt.error == ESP_ERR_TIMEOUT);
        suppress_rx = stuck_low = false;
        cycle_script(negative); next(&c);
        assert(c.latest_attempt.valid && c.last_success.sequence == 2U && installs == 1U && attached);
    }
#else
    assert(scenario == 4 && !c.enabled && c.status == HC_SUBSYSTEM_DISABLED);
    now += 10000000;
    assert(!hc_temperature_sensor_service(&c) && !installs && !transfers && !attached);
#endif
    printf("PASS temperature scenario=%d transfers=%u\n", scenario, transfers);
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    main_dir = root / "main"
    with tempfile.TemporaryDirectory() as directory:
        fixture = Path(directory)
        headers = dict(HEADERS)
        headers["driver/gpio.h"] += GPIO_EXTENSION
        headers["driver/uart.h"] = UART_HEADER
        headers["esp_err.h"] += "\n#define ESP_ERR_NOT_SUPPORTED 0x106\n#define ESP_ERR_INVALID_RESPONSE 0x108\n#define ESP_ERR_INVALID_CRC 0x109\n#define ESP_ERR_NOT_FINISHED 0x10c\n"
        for path, content in headers.items():
            target = fixture / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8")
        harness = fixture / "temperature_test.c"
        harness.write_text(HARNESS, encoding="utf-8")
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "core", main_dir / "telemetry"):
            command.extend(["-I", str(path)])
        binary = fixture / "temperature.exe"
        sources = [str(main_dir / "telemetry/hc_ds18b20.c"),
                   str(main_dir / "telemetry/hc_temperature_sensor.c"), str(harness), "-o", str(binary)]
        subprocess.run(command + sources, check=True)
        for scenario in (0, 1, 2, 3, 5):
            subprocess.run([str(binary), str(scenario)], check=True)
        subprocess.run(command + ["-DHC_TEMPERATURE_ENABLED=0"] + sources, check=True)
        subprocess.run([str(binary), "4"], check=True)


if __name__ == "__main__":
    main()
