#include "hc_temperature_sensor.h"
#include "temperature_sensor_config.h"
#include "hc_telemetry_policy.h"

#if HC_TEMPERATURE_ENABLED
#include "hc_ds18b20.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *const TAG = "HC_TEMP";
static int64_t s_due_us, s_started_us;

static hc_acquisition_mode_t temperature_mode(const hc_temperature_channel_t *c)
{
    return hc_acquisition_mode(c->enabled, c->initialized,
        c->latest_attempt.available && !c->latest_attempt.valid, c->acceleration_requested);
}

static int64_t after_us(int64_t now, int64_t interval)
{
    return now > INT64_MAX - interval ? INT64_MAX : now + interval;
}

static void prepare_uart(hc_temperature_channel_t *channel)
{
    const esp_err_t err = hc_ds18b20_init();
    if (err == ESP_OK)
        ESP_LOGI(TAG, "UART2 OneWire initialized on GPIO23");
    else if (err != channel->initialization_error)
        ESP_LOGW(TAG, "UART2 initialization unavailable: %s", esp_err_to_name(err));
    channel->initialization_error = err;
    channel->initialized = err == ESP_OK;
    channel->mode = temperature_mode(channel);
    channel->status = channel->initialized ? HC_SUBSYSTEM_INITIALIZING : HC_SUBSYSTEM_DEGRADED;
    const int64_t now = esp_timer_get_time();
    s_due_us = channel->initialized ? now : after_us(now, HC_TEMPERATURE_RETRY_INTERVAL_US);
}

static void finish_attempt(hc_temperature_channel_t *channel, const hc_ds18b20_result_t *result)
{
    hc_temperature_measurement_t attempt = {
        .available = true, .sequence = channel->latest_attempt.sequence + 1U,
        .started_us = s_started_us, .sampled_us = result->sampled_us,
        .completed_us = result->completed_us, .temperature_q4 = result->temperature_q4,
        .error = result->error, .sensor_status = result->status,
    };
    attempt.sampled_valid = attempt.started_us >= 0 && attempt.sampled_us > 0 &&
        attempt.sampled_us >= attempt.started_us && attempt.completed_us >= attempt.sampled_us;
    attempt.valid = result->error == ESP_OK && result->status == HC_DS18B20_OK &&
        attempt.sampled_valid && attempt.temperature_q4 >= -55 * 16 &&
        attempt.temperature_q4 <= 125 * 16 &&
        (!channel->latest_attempt.available || attempt.completed_us > channel->latest_attempt.completed_us) &&
        (!channel->last_success.available || attempt.sampled_us > channel->last_success.sampled_us);
    if (attempt.valid) {
        if (channel->latest_attempt.available && !channel->latest_attempt.valid)
            ESP_LOGI(TAG, "Temperature acquisition recovered");
        channel->last_success = attempt;
    } else {
        if (attempt.error == ESP_OK) {
            attempt.error = ESP_ERR_INVALID_STATE;
            attempt.sensor_status = HC_DS18B20_RESPONSE;
        }
        if (!channel->latest_attempt.available || channel->latest_attempt.valid ||
            channel->latest_attempt.error != attempt.error ||
            channel->latest_attempt.sensor_status != attempt.sensor_status)
            ESP_LOGW(TAG, "Temperature acquisition invalid: status=%d error=%s",
                     (int)attempt.sensor_status, esp_err_to_name(attempt.error));
    }
    channel->latest_attempt = attempt;
    channel->acquiring = false;
    channel->status = attempt.valid ? HC_SUBSYSTEM_READY : HC_SUBSYSTEM_DEGRADED;
    channel->mode = temperature_mode(channel);
    /* Normal mode is start-to-start; failures wait from completion. No catch-up. */
    const int64_t retry_from = attempt.completed_us >= s_started_us ?
        attempt.completed_us : s_started_us;
    s_due_us = attempt.valid ? after_us(s_started_us, HC_TEMPERATURE_NORMAL_INTERVAL_US) :
                              after_us(retry_from, HC_TEMPERATURE_RETRY_INTERVAL_US);
}
#endif

void hc_temperature_sensor_init(hc_temperature_channel_t *channel)
{
    *channel = (hc_temperature_channel_t){.enabled = HC_TEMPERATURE_ENABLED != 0,
        .status = HC_SUBSYSTEM_DISABLED, .mode = HC_ACQUISITION_DISABLED};
#if HC_TEMPERATURE_ENABLED
    prepare_uart(channel);
#endif
}

bool hc_temperature_sensor_service(hc_temperature_channel_t *channel)
{
#if HC_TEMPERATURE_ENABLED
    const int64_t now = esp_timer_get_time();
    const hc_acquisition_mode_t mode = temperature_mode(channel);
    const bool changed = channel->mode != mode;
    channel->mode = mode;
    if (now < 0) return changed;
    if (!channel->acquiring) {
        int64_t due = s_due_us;
        if (channel->latest_attempt.valid && mode == HC_ACQUISITION_ACCELERATED)
            due = after_us(channel->latest_attempt.started_us, HC_TEMPERATURE_FAST_INTERVAL_US);
        if (now < due || channel->latest_attempt.sequence == UINT64_MAX) return changed;
        s_started_us = now;
        if (!channel->initialized) prepare_uart(channel);
        esp_err_t err = channel->initialization_error;
        if (err == ESP_OK) err = hc_ds18b20_start(now);
        if (err != ESP_OK) {
            const hc_ds18b20_result_t failed = {.error = err, .status = HC_DS18B20_TRANSPORT,
                .completed_us = esp_timer_get_time()};
            finish_attempt(channel, &failed);
        } else {
            channel->acquiring = true;
        }
        return true;
    }
    hc_ds18b20_result_t result;
    if (!hc_ds18b20_service(now, &result)) return changed;
    finish_attempt(channel, &result);
    return true;
#else
    (void)channel;
    return false;
#endif
}
