#include "hc_current_sensor.h"
#include "current_sensor_config.h"
#include "hc_telemetry_policy.h"

#if HC_CURRENT_ENABLED
#include <stddef.h>
#include "board_config.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *const TAG = "HC_CURRENT";
static adc_oneshot_unit_handle_t s_unit;
static adc_cali_handle_t s_calibration;
static hc_current_measurement_t s_work;
static uint32_t s_sum_mv;
static int64_t s_due_us, s_calibration_retry_us, s_earliest_start_us, s_settings_due_us;
static hc_measurement_context_t s_context;
static bool s_context_observed, s_context_close_pending;
static uint64_t s_refresh_revision;

static hc_acquisition_mode_t current_mode(const hc_current_channel_t *c)
{
    return hc_acquisition_mode(c->enabled, c->initialized,
        c->latest_attempt.available && !c->latest_attempt.valid, c->acceleration_requested);
}

static void request(hc_current_channel_t *c, uint8_t flag)
{
    if ((c->pending_requests & flag) && c->coalesced_requests != UINT32_MAX)
        ++c->coalesced_requests;
    c->pending_requests |= flag;
}

static int64_t after_us(int64_t now, int64_t interval)
{
    return now > INT64_MAX - interval ? INT64_MAX : now + interval;
}

/* Same signed nearest rounding as the V1.0 fit; denominator is positive.
 * Fixed configuration bounds prove that products and rounding fit int64_t. */
static int64_t divide_nearest(int64_t numerator, int64_t denominator)
{
    int64_t q = numerator / denominator;
    const int64_t r = numerator % denominator;
    if (r >= (denominator + 1) / 2) ++q;
    else if (r <= -(denominator + 1) / 2) --q;
    return q;
}

static void initialize_calibration(hc_current_channel_t *channel)
{
    adc_cali_line_fitting_efuse_val_t efuse;
    esp_err_t err = adc_cali_scheme_line_fitting_check_efuse(&efuse);
    if (err == ESP_OK && efuse != ADC_CALI_LINE_FITTING_EFUSE_VAL_EFUSE_TP &&
        efuse != ADC_CALI_LINE_FITTING_EFUSE_VAL_EFUSE_VREF)
        err = ESP_ERR_NOT_SUPPORTED;
    if (err == ESP_OK) {
        const adc_cali_line_fitting_config_t cfg = {
            .unit_id = ADC_UNIT_1, .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_12, .default_vref = 0,
        };
        err = adc_cali_create_scheme_line_fitting(&cfg, &s_calibration);
        if (err == ESP_OK && !s_calibration) err = ESP_ERR_INVALID_STATE;
    }
    channel->calibration_available = err == ESP_OK;
    if (err != channel->calibration_error || err == ESP_OK) {
        if (err == ESP_OK) ESP_LOGI(TAG, "ADC eFuse line fitting ready");
        else ESP_LOGW(TAG, "ADC calibration unavailable: %s", esp_err_to_name(err));
    }
    channel->calibration_error = err;
    s_calibration_retry_us = after_us(esp_timer_get_time(), HC_CURRENT_RETRY_INTERVAL_US);
}

static esp_err_t initialize_adc(void)
{
    /* A failed cleanup does not authorize creating a second unit handle. */
    if (s_unit) {
        const esp_err_t err = adc_oneshot_del_unit(s_unit);
        if (err != ESP_OK) return err;
        s_unit = NULL;
    }
    adc_unit_t unit;
    adc_channel_t channel;
    esp_err_t err = adc_oneshot_io_to_channel(HC_GPIO_CURRENT_MONITOR, &unit, &channel);
    if (err != ESP_OK) return err;
    if (unit != ADC_UNIT_1 || channel != ADC_CHANNEL_7) return ESP_ERR_INVALID_STATE;
    const adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = ADC_UNIT_1, .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    err = adc_oneshot_new_unit(&unit_cfg, &s_unit);
    if (err != ESP_OK) return err;
    if (!s_unit) return ESP_ERR_INVALID_STATE;
    const adc_oneshot_chan_cfg_t channel_cfg = {
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12,
    };
    err = adc_oneshot_config_channel(s_unit, ADC_CHANNEL_7, &channel_cfg);
    if (err != ESP_OK && adc_oneshot_del_unit(s_unit) == ESP_OK) s_unit = NULL;
    return err;
}

static void prepare_adc(hc_current_channel_t *channel)
{
    const esp_err_t err = initialize_adc();
    channel->initialized = err == ESP_OK;
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "ADC1 CH7 GPIO%d initialized; 12-bit, 12 dB", HC_GPIO_CURRENT_MONITOR);
        initialize_calibration(channel);
        channel->status = channel->calibration_available ?
            HC_SUBSYSTEM_INITIALIZING : HC_SUBSYSTEM_DEGRADED;
    } else {
        if (err != channel->initialization_error)
            ESP_LOGW(TAG, "ADC initialization unavailable: %s", esp_err_to_name(err));
        channel->status = HC_SUBSYSTEM_DEGRADED;
    }
    channel->initialization_error = err;
    channel->mode = current_mode(channel);
    const int64_t now = esp_timer_get_time();
    s_due_us = channel->initialized ? now : after_us(now, HC_CURRENT_RETRY_INTERVAL_US);
}

static void finish_batch(hc_current_channel_t *channel, int64_t completed_us, int64_t schedule_from_us)
{
    s_work.available = true;
    s_work.completed_us = completed_us;
    s_work.sequence = channel->latest_attempt.sequence + 1U;
    s_work.statistics_valid = s_work.valid_samples != 0U;
    /* Owner closes the context using a fresh observation after the final ADC read. */
    s_work.settled = false;
    s_context_close_pending = true;
    if (s_work.statistics_valid)
        s_work.mean_mv = (int32_t)((s_sum_mv + s_work.valid_samples / 2U) / s_work.valid_samples);
    s_work.valid = s_work.valid_samples == HC_CURRENT_SAMPLE_COUNT &&
        !s_work.failed_samples && s_work.calibration_available && !s_work.saturated &&
        s_work.started_us >= 0 && completed_us >= s_work.started_us &&
        (!channel->latest_attempt.available || completed_us > channel->latest_attempt.completed_us);
    if (s_work.valid) {
        const int64_t delta_uv = (int64_t)s_work.mean_mv * 1000 - HC_CURRENT_ZERO_OFFSET_UV;
        s_work.current_ua = divide_nearest(delta_uv * INT64_C(1000000),
                                          HC_CURRENT_SENSITIVITY_UV_PER_A);
        s_work.power_uw = divide_nearest(s_work.current_ua * HC_CURRENT_NOMINAL_SUPPLY_MV, 1000);
        s_work.negative = s_work.current_ua < 0;
        s_work.extrapolated = s_work.current_ua < HC_CURRENT_VALIDATED_MIN_UA ||
                              s_work.current_ua > HC_CURRENT_VALIDATED_MAX_UA;
        if (channel->latest_attempt.available && !channel->latest_attempt.valid)
            ESP_LOGI(TAG, "Current acquisition recovered");
        channel->last_success = s_work;
    } else {
        if (s_work.error == ESP_OK) s_work.error = ESP_ERR_INVALID_STATE;
        if (!channel->latest_attempt.available || channel->latest_attempt.valid ||
            channel->latest_attempt.error != s_work.error)
            ESP_LOGW(TAG, "Current acquisition invalid: %s", esp_err_to_name(s_work.error));
    }
    channel->latest_attempt = s_work;
    channel->acquiring = false;
    channel->status = s_work.valid ? HC_SUBSYSTEM_READY : HC_SUBSYSTEM_DEGRADED;
    channel->mode = current_mode(channel);
    s_due_us = after_us(schedule_from_us, s_work.valid ?
                        HC_CURRENT_NORMAL_INTERVAL_US : HC_CURRENT_RETRY_INTERVAL_US);
}

static void take_sample(hc_current_channel_t *channel)
{
    const int64_t started = esp_timer_get_time();
    const unsigned attempts = s_work.valid_samples + s_work.failed_samples;
    if (!attempts) s_work.started_us = started;
    int raw = 0;
    esp_err_t err = adc_oneshot_read(s_unit, ADC_CHANNEL_7, &raw);
    s_work.raw_valid = s_work.voltage_valid = false;
    if (err == ESP_OK) {
        if (raw < 0 || raw > HC_CURRENT_RAW_MAX) err = ESP_ERR_INVALID_RESPONSE;
        else {
            s_work.latest_raw = raw;
            s_work.raw_valid = true;
            if (raw == 0 || raw == HC_CURRENT_RAW_MAX) {
                s_work.saturated = true;
                err = ESP_ERR_INVALID_RESPONSE;
            } else if (!channel->calibration_available) {
                err = channel->calibration_error != ESP_OK ?
                    channel->calibration_error : ESP_ERR_INVALID_STATE;
            } else {
                int mv;
                err = adc_cali_raw_to_voltage(s_calibration, raw, &mv);
                if (err == ESP_OK) {
                    s_work.latest_mv = mv;
                    s_work.voltage_valid = true;
                    if (mv < HC_CURRENT_MIN_MV || mv > HC_CURRENT_MAX_MV)
                        err = ESP_ERR_INVALID_RESPONSE;
                }
            }
        }
    }
    const int64_t completed = esp_timer_get_time();
    if (started < 0 || completed < started) err = ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) {
        if (!s_work.valid_samples || s_work.latest_mv < s_work.min_mv) s_work.min_mv = s_work.latest_mv;
        if (!s_work.valid_samples || s_work.latest_mv > s_work.max_mv) s_work.max_mv = s_work.latest_mv;
        s_sum_mv += (uint32_t)s_work.latest_mv;
        ++s_work.valid_samples;
    } else {
        ++s_work.failed_samples;
        if (s_work.error == ESP_OK) s_work.error = err;
    }
    s_due_us = after_us(completed >= started ? completed : started, HC_CURRENT_SAMPLE_INTERVAL_US);
    s_earliest_start_us = s_due_us;
    if (attempts + 1U == HC_CURRENT_SAMPLE_COUNT)
        finish_batch(channel, completed, completed >= started ? completed : started);
}
#endif

void hc_current_sensor_init(hc_current_channel_t *channel)
{
    *channel = (hc_current_channel_t){.enabled = HC_CURRENT_ENABLED != 0,
        .status = HC_SUBSYSTEM_DISABLED, .mode = HC_ACQUISITION_DISABLED};
#if HC_CURRENT_ENABLED
    prepare_adc(channel);
#endif
}

bool hc_current_sensor_service(hc_current_channel_t *channel)
{
#if HC_CURRENT_ENABLED
    const int64_t now = esp_timer_get_time();
    const hc_acquisition_mode_t mode = current_mode(channel);
    bool changed = channel->mode != mode;
    channel->mode = mode;
    if (now < 0) return changed;
    int64_t due = s_due_us;
    const bool settings_due = (channel->pending_requests & HC_CURRENT_REQUEST_SETTINGS) &&
        now >= s_settings_due_us;
    if (!channel->acquiring && channel->initialized && channel->latest_attempt.valid &&
        mode != HC_ACQUISITION_RETRY) {
        if (mode == HC_ACQUISITION_ACCELERATED)
            due = after_us(channel->latest_attempt.started_us, HC_CURRENT_FAST_INTERVAL_US);
        if (settings_due || (channel->pending_requests & (HC_CURRENT_REQUEST_POWER | HC_CURRENT_REQUEST_REFRESH)))
            due = now;
        if (due < s_earliest_start_us) due = s_earliest_start_us;
    }
    if (now < due) return changed;
    if (!channel->initialized) {
        prepare_adc(channel);
        return true;
    }
    if (!channel->acquiring) {
        /* No wrap of the native sequence or automatic catch-up batches. */
        if (channel->latest_attempt.sequence == UINT64_MAX) return changed;
        if (!channel->calibration_available && now >= s_calibration_retry_us)
            initialize_calibration(channel);
        s_context_close_pending = false;
        s_work = (hc_current_measurement_t){.calibration_available = channel->calibration_available};
        if (s_context_observed) {
            s_work.start_context = s_work.end_context = s_context;
            s_work.context_complete = true;
        }
        channel->pending_requests &= (uint8_t)~(HC_CURRENT_REQUEST_POWER | HC_CURRENT_REQUEST_REFRESH);
        if (settings_due) channel->pending_requests &= (uint8_t)~HC_CURRENT_REQUEST_SETTINGS;
        s_sum_mv = 0;
        channel->acquiring = true;
        changed = true;
    }
    take_sample(channel);
    return changed || !channel->acquiring;
#else
    (void)channel;
    return false;
#endif
}

bool hc_current_sensor_observe(hc_current_channel_t *channel,
                               const hc_measurement_context_t *context,
                               uint64_t refresh_revision)
{
#if HC_CURRENT_ENABLED
    const int64_t now = esp_timer_get_time();
    if (now < 0) return false;
    const uint8_t before = channel->pending_requests;
    const uint32_t coalesced = channel->coalesced_requests;
    s_context_observed = hc_context_valid(context);
    if (s_context_observed && s_context.valid &&
        (context->power_context_revision < s_context.power_context_revision ||
         context->power_completion_revision < s_context.power_completion_revision ||
         context->settings_revision < s_context.settings_revision ||
         context->confirmed_settings_revision < s_context.confirmed_settings_revision))
        s_context_observed = false;
    if (s_context_observed) {
        if (!s_context.valid || context->power_completion_revision != s_context.power_completion_revision)
            request(channel, HC_CURRENT_REQUEST_POWER);
        if (context->presentation_valid && (!s_context.presentation_valid ||
            context->confirmed_settings_revision != s_context.confirmed_settings_revision)) {
            request(channel, HC_CURRENT_REQUEST_SETTINGS);
            s_settings_due_us = after_us(now, HC_CURRENT_SETTINGS_DEBOUNCE_US);
        }
        s_context = *context;
    }
    if (channel->acquiring) {
        if (!s_context_observed) {
            s_work.context_complete = false;
            s_work.end_context.valid = false;
        } else {
            if (s_work.start_context.valid && !hc_context_equal(&s_work.start_context, &s_context))
                s_work.context_changed = true;
            s_work.end_context = s_context;
        }
    }
    if (refresh_revision > s_refresh_revision) {
        s_refresh_revision = refresh_revision;
        const hc_current_measurement_t *a = &channel->latest_attempt;
        if (!a->available || !a->valid || a->completed_us < 0 || now < a->completed_us ||
            now - a->completed_us >= HC_CURRENT_CACHE_MAX_AGE_US) {
            if (channel->acquiring) {
                if (channel->coalesced_requests != UINT32_MAX) ++channel->coalesced_requests;
            } else request(channel, HC_CURRENT_REQUEST_REFRESH);
        }
    }
    return before != channel->pending_requests || coalesced != channel->coalesced_requests;
#else
    (void)channel; (void)context; (void)refresh_revision;
    return false;
#endif
}

void hc_current_sensor_close_context(hc_current_channel_t *channel)
{
#if HC_CURRENT_ENABLED
    hc_current_measurement_t *a = &channel->latest_attempt;
    if (!s_context_close_pending || !a->available || channel->acquiring) return;
    s_context_close_pending = false;
    if (!s_context_observed) {
        a->context_complete = false;
        a->end_context.valid = false;
    } else {
        a->end_context = s_context;
        if (a->start_context.valid && !hc_context_equal(&a->start_context, &s_context))
            a->context_changed = true;
    }
    a->settled = a->context_complete && !a->context_changed &&
        hc_context_settled(&a->start_context) && hc_context_settled(&a->end_context);
    if (a->valid && channel->last_success.sequence == a->sequence)
        channel->last_success = *a;
#else
    (void)channel;
#endif
}
