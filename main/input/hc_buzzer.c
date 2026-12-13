#include <stddef.h>
#include <stdint.h>
#include <limits.h>
#include "hc_buzzer.h"
#include "board_config.h"
#include "input_config.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_timer.h"

#define HC_BUZZER_MODE    LEDC_HIGH_SPEED_MODE
#define HC_BUZZER_TIMER   LEDC_TIMER_0
#define HC_BUZZER_CHANNEL LEDC_CHANNEL_0
#define HC_BUZZER_LIMIT_INTERVAL_US 500000LL

_Static_assert(HC_BUZZER_DUTY >= 1U && HC_BUZZER_DUTY <= 1023U,
               "Buzzer duty must be 1..1023 at 10-bit resolution");

typedef struct {
    uint16_t frequency_hz;
    uint16_t duration_ms;
} buzzer_note_t;

typedef enum {
    BUZZER_PRIORITY_ROTATION = 0,
    BUZZER_PRIORITY_SHORT_PRESS,
    BUZZER_PRIORITY_TRANSITION,
    BUZZER_PRIORITY_EMERGENCY = 3,
} buzzer_priority_t;

static const buzzer_note_t s_rotation_notes[] = {{2000, 25}};
static const buzzer_note_t s_short_press_notes[] = {{2400, 60}};
static const buzzer_note_t s_active_notes[] = {
    {1600, 100}, {2048, 100}, {2600, 100},
};
static const buzzer_note_t s_standby_notes[] = {
    {2600, 100}, {2048, 100}, {1600, 100},
};
static const buzzer_note_t s_mode_brightness_notes[] = {{2048, 40}};
static const buzzer_note_t s_mode_animation_notes[] = {
    {1800, 50}, {2400, 50},
};
static const buzzer_note_t s_mode_parameter_notes[] = {
    {2200, 40}, {1800, 40}, {2600, 40},
};
static const buzzer_note_t s_diagnostic_complete_notes[] = {
    {2200, 60}, {2800, 60}, {3400, 100},
};
static const buzzer_note_t s_limit_reached_notes[] = {
    {1200, 40}, {900, 40},
};

static const char *TAG = "BUZZER";
static bool s_initialized;
static bool s_failed;
static esp_err_t s_last_error;
static const buzzer_note_t *s_notes;
static size_t s_note_count;
static size_t s_note_index;
static buzzer_priority_t s_priority;
static bool s_restart;
static int64_t s_deadline_us;
static bool s_limit_request_valid;
static int64_t s_last_limit_request_us;
static bool s_emergency_active;
static int64_t s_emergency_started_us, s_emergency_deadline_us;
static int s_emergency_step;
static bool s_emergency_event_seen;
static int64_t s_emergency_event_us;

static void fail_audio(const char *operation, esp_err_t error)
{
    s_initialized = false;
    s_failed = true;
    s_last_error = error;
    s_emergency_active = false;
    s_notes = NULL;
    s_note_count = 0;
    ESP_LOGE(TAG, "%s failed: %s; audio disabled", operation, esp_err_to_name(error));
}

static void silence_after_error(bool stop_channel)
{
    if (stop_channel) {
        esp_err_t err = ledc_stop(HC_BUZZER_MODE, HC_BUZZER_CHANNEL, 0);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "PWM cleanup failed: %s", esp_err_to_name(err));
        }
    }
    esp_err_t err = gpio_set_level(HC_GPIO_BUZZER, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GPIO silence preload failed: %s", esp_err_to_name(err));
    }
    /* Output mode disconnects the failed peripheral from this GPIO. */
    err = gpio_set_direction(HC_GPIO_BUZZER, GPIO_MODE_OUTPUT);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GPIO silence output failed: %s", esp_err_to_name(err));
    }
}

esp_err_t hc_buzzer_init(void)
{
    if (s_initialized || s_failed) return ESP_ERR_INVALID_STATE;

    esp_err_t err = gpio_set_level(HC_GPIO_BUZZER, 0);
    if (err == ESP_OK) {
        gpio_config_t config = {
            .pin_bit_mask = 1ULL << HC_GPIO_BUZZER,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        err = gpio_config(&config);
    }
    if (err != ESP_OK) {
        fail_audio("GPIO initialization", err);
        return err;
    }

    ledc_timer_config_t timer_config = {
        .speed_mode = HC_BUZZER_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = HC_BUZZER_TIMER,
        .freq_hz = 2000,
        .clk_cfg = LEDC_USE_APB_CLK,
    };
    err = ledc_timer_config(&timer_config);
    if (err != ESP_OK) {
        fail_audio("Timer initialization", err);
        return err;
    }
    ledc_channel_config_t channel_config = {
        .gpio_num = HC_GPIO_BUZZER,
        .speed_mode = HC_BUZZER_MODE,
        .channel = HC_BUZZER_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = HC_BUZZER_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    err = ledc_channel_config(&channel_config);
    if (err != ESP_OK) {
        fail_audio("Channel initialization", err);
        silence_after_error(false);
        return err;
    }
    err = ledc_stop(HC_BUZZER_MODE, HC_BUZZER_CHANNEL, 0);
    if (err != ESP_OK) {
        fail_audio("Initial stop", err);
        silence_after_error(false);
        return err;
    }
    s_initialized = true;
    ESP_LOGI(TAG, "GPIO%d LEDC timer0/channel0; 10-bit duty=%u/1024; silent",
             HC_GPIO_BUZZER, (unsigned)HC_BUZZER_DUTY);
    return ESP_OK;
}

bool hc_buzzer_request(hc_buzzer_event_t event)
{
    if (!s_initialized || s_failed || s_emergency_active) return false;

    const buzzer_note_t *notes;
    size_t count;
    buzzer_priority_t priority;
    switch (event) {
    case HC_BUZZER_ROTATION:
        notes = s_rotation_notes;
        count = sizeof(s_rotation_notes) / sizeof(s_rotation_notes[0]);
        priority = BUZZER_PRIORITY_ROTATION;
        break;
    case HC_BUZZER_SHORT_PRESS:
        notes = s_short_press_notes;
        count = sizeof(s_short_press_notes) / sizeof(s_short_press_notes[0]);
        priority = BUZZER_PRIORITY_SHORT_PRESS;
        break;
    case HC_BUZZER_ACTIVE:
        notes = s_active_notes;
        count = sizeof(s_active_notes) / sizeof(s_active_notes[0]);
        priority = BUZZER_PRIORITY_TRANSITION;
        break;
    case HC_BUZZER_STANDBY:
        notes = s_standby_notes;
        count = sizeof(s_standby_notes) / sizeof(s_standby_notes[0]);
        priority = BUZZER_PRIORITY_TRANSITION;
        break;
    case HC_BUZZER_MODE_BRIGHTNESS:
        notes = s_mode_brightness_notes;
        count = sizeof(s_mode_brightness_notes) / sizeof(s_mode_brightness_notes[0]);
        priority = BUZZER_PRIORITY_SHORT_PRESS;
        break;
    case HC_BUZZER_MODE_ANIMATION:
        notes = s_mode_animation_notes;
        count = sizeof(s_mode_animation_notes) / sizeof(s_mode_animation_notes[0]);
        priority = BUZZER_PRIORITY_SHORT_PRESS;
        break;
    case HC_BUZZER_MODE_PARAMETER:
        notes = s_mode_parameter_notes;
        count = sizeof(s_mode_parameter_notes) / sizeof(s_mode_parameter_notes[0]);
        priority = BUZZER_PRIORITY_SHORT_PRESS;
        break;
    case HC_BUZZER_DIAGNOSTIC_COMPLETE:
        notes = s_diagnostic_complete_notes;
        count = sizeof(s_diagnostic_complete_notes) / sizeof(s_diagnostic_complete_notes[0]);
        priority = BUZZER_PRIORITY_SHORT_PRESS;
        break;
    case HC_BUZZER_LIMIT_REACHED:
        notes = s_limit_reached_notes;
        count = sizeof(s_limit_reached_notes) / sizeof(s_limit_reached_notes[0]);
        priority = BUZZER_PRIORITY_SHORT_PRESS;
        break;
    default:
        return false;
    }
    if (s_notes && priority < s_priority) return false;
    int64_t limit_request_us = 0;
    if (event == HC_BUZZER_LIMIT_REACHED) {
        if (s_notes == s_limit_reached_notes) return false;
        limit_request_us = esp_timer_get_time();
        if (s_limit_request_valid &&
            limit_request_us - s_last_limit_request_us < HC_BUZZER_LIMIT_INTERVAL_US) return false;
    }

    s_notes = notes;
    s_note_count = count;
    s_note_index = 0;
    s_priority = priority;
    s_restart = true;
    if (event == HC_BUZZER_LIMIT_REACHED) {
        s_last_limit_request_us = limit_request_us;
        s_limit_request_valid = true;
    }
    return true;
}

static bool begin_emergency(int64_t now_us, bool replace_active)
{
    if (now_us < 0 || !s_initialized || s_failed || (s_emergency_active && !replace_active)) return false;
    s_notes = NULL;
    s_note_count = 0;
    s_restart = false;
    s_priority = BUZZER_PRIORITY_EMERGENCY;
    s_emergency_active = true;
    s_emergency_started_us = now_us;
    int64_t duration_us = (int64_t)HC_SAFETY_ALARM_MS * 1000LL;
    s_emergency_deadline_us = now_us > INT64_MAX - duration_us ? INT64_MAX : now_us + duration_us;
    s_emergency_step = -1;
    hc_buzzer_service();
    return true;
}

bool hc_buzzer_request_emergency(int64_t now_us)
{
    return begin_emergency(now_us, false);
}

bool hc_buzzer_request_emergency_event(int64_t accepted_us)
{
    /* Safety supplies the immutable acceptance timestamp of a new event.
     * Keep its identity after playback stops, so duplicates cannot replay it. */
    if (accepted_us < 0 || accepted_us > esp_timer_get_time() ||
        (s_emergency_event_seen && accepted_us <= s_emergency_event_us)) return false;
    if (!begin_emergency(accepted_us, true)) return false;
    s_emergency_event_seen = true;
    s_emergency_event_us = accepted_us;
    return true;
}

esp_err_t hc_buzzer_get_emergency_status(int64_t now_us, hc_buzzer_emergency_status_t *out_status)
{
    if (now_us < 0 || !out_status) return ESP_ERR_INVALID_ARG;
    *out_status = (hc_buzzer_emergency_status_t){
        .active = s_emergency_active, .available = s_initialized && !s_failed,
        .started_us = s_emergency_started_us, .deadline_us = s_emergency_deadline_us,
        .last_error = s_last_error,
    };
    return ESP_OK;
}

void hc_buzzer_service(void)
{
    if (!s_initialized || s_failed) return;
    if (s_emergency_active) {
        int64_t now_us = esp_timer_get_time();
        if (now_us >= s_emergency_deadline_us) {
            s_emergency_active = false;
            s_priority = BUZZER_PRIORITY_ROTATION;
            (void)hc_buzzer_stop();
            return;
        }
        if (now_us < s_emergency_started_us) {
            fail_audio("Emergency monotonic clock", ESP_ERR_INVALID_STATE);
            silence_after_error(true);
            return;
        }
        const int64_t first_us = (int64_t)HC_SAFETY_ALARM_A_MS * 1000LL;
        const int64_t second_us = (int64_t)HC_SAFETY_ALARM_B_MS * 1000LL;
        const int64_t cycle_us = first_us + second_us + (int64_t)HC_SAFETY_ALARM_SILENCE_MS * 1000LL;
        int64_t phase_us = (now_us - s_emergency_started_us) % cycle_us;
        int step = phase_us < first_us ? 0 : phase_us < first_us + second_us ? 1 : 2;
        if (step == s_emergency_step) return;
        esp_err_t err;
        if (step == 2) {
            err = ledc_stop(HC_BUZZER_MODE, HC_BUZZER_CHANNEL, 0);
        } else {
            err = ledc_set_freq(HC_BUZZER_MODE, HC_BUZZER_TIMER,
                                step == 0 ? HC_SAFETY_ALARM_A_HZ : HC_SAFETY_ALARM_B_HZ);
            if (err == ESP_OK) err = ledc_set_duty(HC_BUZZER_MODE, HC_BUZZER_CHANNEL, HC_BUZZER_DUTY);
            if (err == ESP_OK) err = ledc_update_duty(HC_BUZZER_MODE, HC_BUZZER_CHANNEL);
        }
        if (err != ESP_OK) {
            fail_audio("Emergency playback", err);
            silence_after_error(true);
            return;
        }
        s_emergency_step = step;
        return;
    }
    if (!s_notes) return;
    if (!s_restart) {
        if (esp_timer_get_time() < s_deadline_us) return;
        s_note_index++;
        if (s_note_index >= s_note_count) {
            (void)hc_buzzer_stop();
            return;
        }
    }
    s_restart = false;
    const buzzer_note_t *note = &s_notes[s_note_index];
    esp_err_t err = ledc_set_freq(HC_BUZZER_MODE, HC_BUZZER_TIMER, note->frequency_hz);
    if (err == ESP_OK) err = ledc_set_duty(HC_BUZZER_MODE, HC_BUZZER_CHANNEL, HC_BUZZER_DUTY);
    if (err == ESP_OK) err = ledc_update_duty(HC_BUZZER_MODE, HC_BUZZER_CHANNEL);
    if (err != ESP_OK) {
        fail_audio("Note playback", err);
        silence_after_error(true);
        return;
    }
    s_deadline_us = esp_timer_get_time() + (int64_t)note->duration_ms * 1000;
}

esp_err_t hc_buzzer_stop(void)
{
    if (!s_initialized || s_failed || s_emergency_active) return ESP_ERR_INVALID_STATE;
    s_notes = NULL;
    s_note_count = 0;
    s_restart = false;
    esp_err_t err = ledc_stop(HC_BUZZER_MODE, HC_BUZZER_CHANNEL, 0);
    if (err != ESP_OK) {
        fail_audio("Stop", err);
        silence_after_error(false);
    }
    return err;
}
