"""Native host tests of the actual M04.A current acquisition with SDK mocks.

Run: python -B verification/test_current_sensor.py --cc gcc
No physical ADC, electrical or protective qualification.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

from test_transport import HEADERS

ADC_HEADERS = {
    "esp_adc/adc_oneshot.h": """#pragma once
#include "esp_err.h"
typedef void *adc_oneshot_unit_handle_t;
typedef int adc_unit_t;
typedef int adc_channel_t;
#define ADC_UNIT_1 0
#define ADC_CHANNEL_7 7
#define ADC_ATTEN_DB_12 3
#define ADC_BITWIDTH_12 12
#define ADC_ULP_MODE_DISABLE 0
typedef struct { adc_unit_t unit_id; int ulp_mode; } adc_oneshot_unit_init_cfg_t;
typedef struct { int atten, bitwidth; } adc_oneshot_chan_cfg_t;
esp_err_t adc_oneshot_io_to_channel(int gpio, adc_unit_t *unit, adc_channel_t *channel);
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *cfg, adc_oneshot_unit_handle_t *out);
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t unit, adc_channel_t channel, const adc_oneshot_chan_cfg_t *cfg);
esp_err_t adc_oneshot_del_unit(adc_oneshot_unit_handle_t unit);
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t unit, adc_channel_t channel, int *out);
""",
    "esp_adc/adc_cali.h": """#pragma once
#include "esp_err.h"
typedef void *adc_cali_handle_t;
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t handle, int raw, int *mv);
""",
    "esp_adc/adc_cali_scheme.h": """#pragma once
#include "adc_oneshot.h"
#include "adc_cali.h"
typedef enum { ADC_CALI_LINE_FITTING_EFUSE_VAL_EFUSE_TP,
ADC_CALI_LINE_FITTING_EFUSE_VAL_EFUSE_VREF,
ADC_CALI_LINE_FITTING_EFUSE_VAL_DEFAULT_VREF } adc_cali_line_fitting_efuse_val_t;
typedef struct { adc_unit_t unit_id; int atten, bitwidth, default_vref; } adc_cali_line_fitting_config_t;
esp_err_t adc_cali_scheme_line_fitting_check_efuse(adc_cali_line_fitting_efuse_val_t *out);
esp_err_t adc_cali_create_scheme_line_fitting(const adc_cali_line_fitting_config_t *cfg, adc_cali_handle_t *out);
""",
}

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "hc_current_sensor.h"
#include "current_sensor_config.h"
#include "hc_telemetry_policy.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_timer.h"

static int unit_token, cal_token;
static int64_t now = 1000, last_read_end = -1;
static unsigned reads, create_calls, cal_calls, delete_calls, bad_sample;
static int voltage = 1690;
static bool init_fail, no_efuse;

int64_t esp_timer_get_time(void) { return now; }
const char *esp_err_to_name(esp_err_t err) { (void)err; return "mock"; }
void mock_log(const char *tag, const char *fmt, ...) { (void)tag; (void)fmt; }

esp_err_t adc_oneshot_io_to_channel(int gpio, adc_unit_t *unit, adc_channel_t *channel)
{
    assert(gpio == 35); *unit = ADC_UNIT_1; *channel = ADC_CHANNEL_7; return ESP_OK;
}
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *cfg, adc_oneshot_unit_handle_t *out)
{
    assert(cfg->unit_id == ADC_UNIT_1 && cfg->ulp_mode == ADC_ULP_MODE_DISABLE);
    ++create_calls; *out = &unit_token; return ESP_OK;
}
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t unit, adc_channel_t channel, const adc_oneshot_chan_cfg_t *cfg)
{
    assert(unit == &unit_token && channel == ADC_CHANNEL_7);
    assert(cfg->atten == ADC_ATTEN_DB_12 && cfg->bitwidth == ADC_BITWIDTH_12);
    return init_fail ? ESP_FAIL : ESP_OK;
}
esp_err_t adc_oneshot_del_unit(adc_oneshot_unit_handle_t unit)
{
    assert(unit == &unit_token); ++delete_calls; return ESP_OK;
}
esp_err_t adc_cali_scheme_line_fitting_check_efuse(adc_cali_line_fitting_efuse_val_t *out)
{
    *out = no_efuse ? ADC_CALI_LINE_FITTING_EFUSE_VAL_DEFAULT_VREF :
                      ADC_CALI_LINE_FITTING_EFUSE_VAL_EFUSE_VREF;
    return ESP_OK;
}
esp_err_t adc_cali_create_scheme_line_fitting(const adc_cali_line_fitting_config_t *cfg, adc_cali_handle_t *out)
{
    assert(cfg->unit_id == ADC_UNIT_1 && cfg->atten == ADC_ATTEN_DB_12 &&
           cfg->bitwidth == ADC_BITWIDTH_12 && cfg->default_vref == 0 && !no_efuse);
    ++cal_calls; *out = &cal_token; return ESP_OK;
}
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t unit, adc_channel_t channel, int *out)
{
    assert(unit == &unit_token && channel == ADC_CHANNEL_7);
    assert(last_read_end < 0 || now - last_read_end >= HC_CURRENT_SAMPLE_INTERVAL_US);
    ++reads; now += 37; last_read_end = now;
    *out = reads == bad_sample ? 4095 : 2000;
    return ESP_OK;
}
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t handle, int raw, int *mv)
{
    assert(handle == &cal_token && raw == 2000);
    *mv = voltage; return ESP_OK;
}

#if HC_CURRENT_ENABLED
static void batch(hc_current_channel_t *c)
{
    const unsigned before = reads;
    assert(hc_current_sensor_service(c) && c->acquiring && reads == before + 1U);
    for (unsigned i = 1; i < HC_CURRENT_SAMPLE_COUNT; ++i) {
        now = last_read_end + HC_CURRENT_SAMPLE_INTERVAL_US - 1;
        assert(!hc_current_sensor_service(c) && reads == before + i);
        ++now;
        const bool changed = hc_current_sensor_service(c);
        assert(changed == (i + 1U == HC_CURRENT_SAMPLE_COUNT));
        assert(reads == before + i + 1U);
    }
    assert(!c->acquiring && c->latest_attempt.available);
    assert(c->latest_attempt.completed_us == last_read_end);
    assert(c->latest_attempt.completed_us - c->latest_attempt.started_us >= 300000);
}

static void next_batch(hc_current_channel_t *c)
{
    now = c->latest_attempt.completed_us + HC_CURRENT_RETRY_INTERVAL_US - 1;
    const unsigned before = reads;
    assert(!hc_current_sensor_service(c) && reads == before);
    ++now;
    batch(c);
}
#endif

int main(int argc, char **argv)
{
    assert(argc == 2);
    const int scenario = atoi(argv[1]);
    hc_current_channel_t c = {0};
    init_fail = scenario == 2;
    no_efuse = scenario == 1;
    hc_current_sensor_init(&c);
    assert(!reads && !c.latest_attempt.available);
#if HC_CURRENT_ENABLED
    assert(c.enabled && create_calls == 1U);
    if (scenario == 2) {
        assert(!c.initialized && delete_calls == 1U && !cal_calls);
        now += HC_CURRENT_RETRY_INTERVAL_US - 1;
        assert(!hc_current_sensor_service(&c) && !reads && create_calls == 1U);
        ++now; init_fail = false;
        assert(hc_current_sensor_service(&c) && c.initialized && c.calibration_available && !reads);
        assert(create_calls == 2U && cal_calls == 1U);
        batch(&c);
        assert(c.latest_attempt.valid);
    } else if (scenario == 1) {
        assert(c.initialized && !c.calibration_available && !cal_calls);
        batch(&c);
        assert(!c.latest_attempt.valid && c.latest_attempt.failed_samples == 16U &&
               !c.last_success.available && c.latest_attempt.raw_valid &&
               !c.latest_attempt.voltage_valid);
        no_efuse = false;
        next_batch(&c);
        assert(cal_calls == 1U && c.latest_attempt.valid && c.last_success.sequence == 2U);
    } else if (scenario == 4) {
        hc_measurement_context_t ctx = {.valid = true, .power_state = HC_CONTEXT_STANDBY,
            .power_context_revision = 1, .power_completion_revision = 1};
        assert(hc_current_sensor_observe(&c, &ctx, 0));
        batch(&c);
        assert(!c.latest_attempt.settled); /* Await post-batch observation. */
        hc_current_sensor_observe(&c, &ctx, 0);
        hc_current_sensor_close_context(&c);
        assert(c.latest_attempt.settled && c.last_success.settled);
        const int64_t first_start = c.latest_attempt.started_us;
        c.acceleration_requested = true;
        now = first_start + HC_CURRENT_FAST_INTERVAL_US - 1;
        assert(hc_current_sensor_service(&c) && c.mode == HC_ACQUISITION_ACCELERATED && !c.acquiring);
        assert(!hc_current_sensor_service(&c));
        ++now; batch(&c);
        ctx.power_context_revision++;
        hc_current_sensor_observe(&c, &ctx, 0);
        hc_current_sensor_close_context(&c);
        assert(c.latest_attempt.context_changed && !c.latest_attempt.settled && c.latest_attempt.valid);
        c.acceleration_requested = false;
        now += 20000;
        assert(hc_current_sensor_service(&c) && c.mode == HC_ACQUISITION_NORMAL && !c.acquiring);
        ctx.power_state = HC_CONTEXT_ACTIVE; ctx.power_context_revision++;
        ctx.power_completion_revision++; ctx.presentation_valid = true;
        ctx.settings_revision = ctx.confirmed_settings_revision = 1;
        assert(hc_current_sensor_observe(&c, &ctx, 0));
        batch(&c); /* Power change immediate; settings debounce remains pending. */
        assert(c.pending_requests == HC_CURRENT_REQUEST_SETTINGS);
        hc_current_sensor_observe(&c, &ctx, 0); hc_current_sensor_close_context(&c);
        assert(c.latest_attempt.settled);
        ctx.settings_revision = ctx.confirmed_settings_revision = 2;
        assert(hc_current_sensor_observe(&c, &ctx, 0));
        const int64_t settings_due = now + HC_CURRENT_SETTINGS_DEBOUNCE_US;
        ctx.settings_revision = ctx.confirmed_settings_revision = 3;
        now += 100000;
        assert(hc_current_sensor_observe(&c, &ctx, 0));
        now = settings_due;
        assert(!hc_current_sensor_service(&c)); /* Last change restarts debounce. */
        now = settings_due + 100000;
        bad_sample = reads + 1U;
        batch(&c);
        assert(c.mode == HC_ACQUISITION_RETRY && !c.latest_attempt.valid);
        c.acceleration_requested = true;
        assert(hc_current_sensor_observe(&c, &ctx, 1));
        now = c.latest_attempt.completed_us + HC_CURRENT_RETRY_INTERVAL_US - 1;
        assert(!hc_current_sensor_service(&c) && c.mode == HC_ACQUISITION_RETRY);
        ++now; batch(&c);
        hc_current_sensor_observe(&c, NULL, 1); hc_current_sensor_close_context(&c);
        assert(c.latest_attempt.valid && !c.latest_attempt.context_complete && !c.latest_attempt.settled);
        assert(c.mode == HC_ACQUISITION_ACCELERATED && !c.pending_requests);
        const int64_t done = c.latest_attempt.completed_us;
        hc_sensor_quality_t q = hc_current_quality(&c, 0, done + HC_CURRENT_CACHE_MAX_AGE_US);
        assert(q.valid && !q.fresh && q.usable && !q.overdue && q.health == HC_SENSOR_STALE);
        q = hc_current_quality(&c, 0, done + HC_CURRENT_SAFETY_OVERDUE_US);
        assert(q.valid && !q.usable && q.overdue);
        q = hc_current_quality(&c, 0, done - 1);
        assert(!q.valid && q.health == HC_SENSOR_INVALID_TIMESTAMP);
    } else {
        assert(c.initialized && c.calibration_available && cal_calls == 1U);
        batch(&c);
        assert(c.latest_attempt.valid && c.latest_attempt.sequence == 1U &&
               c.latest_attempt.valid_samples == 16U && !c.latest_attempt.failed_samples &&
               c.latest_attempt.mean_mv == 1690 && c.latest_attempt.min_mv == 1690 &&
               c.latest_attempt.max_mv == 1690 && c.latest_attempt.current_ua == 1214524 &&
               c.latest_attempt.power_uw == 14574288 && !c.latest_attempt.extrapolated);
        bad_sample = reads + 1U;
        next_batch(&c);
        assert(!c.latest_attempt.valid && c.latest_attempt.saturated &&
               c.latest_attempt.valid_samples == 15U && c.latest_attempt.failed_samples == 1U &&
               c.last_success.sequence == 1U && c.last_success.current_ua == 1214524);
        voltage = 1675;
        next_batch(&c);
        assert(c.latest_attempt.valid && c.latest_attempt.negative && c.latest_attempt.extrapolated &&
               c.latest_attempt.current_ua == -66980 && c.latest_attempt.power_uw == -803760 &&
               c.last_success.sequence == 3U);
        voltage = 2450;
        next_batch(&c);
        assert(c.latest_attempt.valid && c.latest_attempt.extrapolated &&
               c.latest_attempt.current_ua == 66144041);
        voltage = 2451;
        next_batch(&c);
        assert(!c.latest_attempt.valid && c.latest_attempt.failed_samples == 16U &&
               c.last_success.sequence == 4U && create_calls == 1U && cal_calls == 1U);
    }
#else
    assert(scenario == 3 && !c.enabled && c.status == HC_SUBSYSTEM_DISABLED);
    now += 10000000;
    assert(!hc_current_sensor_service(&c) && !create_calls && !cal_calls && !reads);
#endif
    printf("PASS current sensor scenario=%d reads=%u\n", scenario, reads);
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
        headers = dict(HEADERS, **ADC_HEADERS)
        headers["esp_err.h"] += "\n#define ESP_ERR_NOT_SUPPORTED 0x106\n#define ESP_ERR_INVALID_RESPONSE 0x108\n"
        for path, content in headers.items():
            target = fixture / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8")
        harness = fixture / "current_test.c"
        harness.write_text(HARNESS, encoding="utf-8")
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "core", main_dir / "telemetry"):
            command.extend(["-I", str(path)])
        binary = fixture / "current.exe"
        sources = [str(main_dir / "telemetry/hc_current_sensor.c"), str(harness), "-o", str(binary)]
        subprocess.run(command + sources, check=True)
        for scenario in (0, 1, 2, 4):
            subprocess.run([str(binary), str(scenario)], check=True)
        subprocess.run(command + ["-DHC_CURRENT_ENABLED=0"] + sources, check=True)
        subprocess.run([str(binary), "3"], check=True)


if __name__ == "__main__":
    main()
