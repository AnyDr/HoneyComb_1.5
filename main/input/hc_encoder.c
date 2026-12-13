#include "hc_encoder.h"
#include "board_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_timer.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"

_Static_assert(HC_GPIO_EC11_A == GPIO_NUM_33 &&
               HC_GPIO_EC11_B == GPIO_NUM_32, "A/B snapshot requires GPIO33/32");
_Static_assert(HC_ENCODER_TRANSITIONS_PER_DETENT == 2 ||
               HC_ENCODER_TRANSITIONS_PER_DETENT == 4, "Use 2 or 4 transitions");
_Static_assert(HC_ENCODER_DIRECTION == 1 || HC_ENCODER_DIRECTION == -1,
               "Direction must be +1 or -1");
_Static_assert(HC_ENCODER_BUTTON_DEBOUNCE_MS > 0 &&
               HC_ENCODER_LONG_PRESS_MS > 0, "Button intervals must be positive");
_Static_assert(HC_ENCODER_DOUBLE_CLICK_MS > 0, "Click window must be positive");

static const int8_t s_transition_table[16] = {
     0,  1, -1,  0,
    -1,  0,  0,  1,
     1,  0,  0, -1,
     0, -1,  1,  0,
};

static StaticQueue_t s_queue_control;
static uint8_t s_queue_storage[HC_ENCODER_QUEUE_LENGTH *
                               sizeof(hc_encoder_rotation_event_t)];
static QueueHandle_t s_rotation_queue;
static uint8_t s_previous_ab;
static int8_t s_transitions;
static portMUX_TYPE s_drop_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_dropped_events;

static bool s_button_candidate;
static bool s_button_stable;
static bool s_button_armed;
static bool s_long_fired;
static int64_t s_candidate_since_us;
static int64_t s_press_since_us;
/* First observed raw press, not the later debounce/long-press time. */
static int64_t s_gesture_started_us;
static bool s_click_pending;
static bool s_second_press;
static bool s_click_suppressed;
static int64_t s_click_deadline_us;

static uint8_t read_ab(void)
{
    return (uint8_t)(REG_READ(GPIO_IN1_REG) & 3U);
}

static void encoder_isr(void *arg)
{
    (void)arg;
    uint8_t ab = read_ab();
    if (ab == s_previous_ab) return;

    hc_encoder_rotation_event_t event = {
        .time_us = esp_timer_get_time(),
        .previous_ab = s_previous_ab,
        .ab = ab,
        .invalid = ((s_previous_ab ^ ab) == 3U),
    };
    event.transition = s_transition_table[(s_previous_ab << 2) | ab];
    s_previous_ab = ab;

    if (event.invalid) {
        s_transitions = 0;
    } else {
        s_transitions += event.transition;
        if (s_transitions == HC_ENCODER_TRANSITIONS_PER_DETENT ||
            s_transitions == -HC_ENCODER_TRANSITIONS_PER_DETENT) {
            event.steps = (s_transitions > 0 ? 1 : -1) * HC_ENCODER_DIRECTION;
            s_transitions = 0;
        }
    }

    if (!HC_ENCODER_RAW_AB_LOG && !event.steps && !event.invalid) return;

    BaseType_t task_woken = pdFALSE;
    if (xQueueSendFromISR(s_rotation_queue, &event, &task_woken) != pdTRUE) {
        portENTER_CRITICAL_ISR(&s_drop_lock);
        if (s_dropped_events != UINT32_MAX) s_dropped_events++;
        portEXIT_CRITICAL_ISR(&s_drop_lock);
    }
    if (task_woken) portYIELD_FROM_ISR();
}

esp_err_t hc_encoder_init(void)
{
    if (s_rotation_queue) return ESP_ERR_INVALID_STATE;

    gpio_config_t input_config = {
        .pin_bit_mask = (1ULL << HC_GPIO_EC11_A) |
                        (1ULL << HC_GPIO_EC11_B) |
                        (1ULL << HC_GPIO_EC11_SWITCH),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&input_config);
    if (err != ESP_OK) return err;

    s_rotation_queue = xQueueCreateStatic(HC_ENCODER_QUEUE_LENGTH,
                                         sizeof(hc_encoder_rotation_event_t),
                                         s_queue_storage, &s_queue_control);
    if (!s_rotation_queue) return ESP_FAIL;

    s_previous_ab = read_ab();
    s_transitions = 0;
    s_dropped_events = 0;
    s_button_candidate = gpio_get_level(HC_GPIO_EC11_SWITCH) == 0;
    s_button_stable = s_button_candidate;
    s_button_armed = !s_button_candidate;
    s_long_fired = false;
    s_candidate_since_us = esp_timer_get_time();
    s_press_since_us = 0;
    s_gesture_started_us = -1;
    s_click_pending = false;
    s_second_press = false;
    s_click_suppressed = false;
    s_click_deadline_us = 0;

    err = gpio_install_isr_service(0);
    if (err != ESP_OK) goto fail_queue;
    err = gpio_isr_handler_add(HC_GPIO_EC11_A, encoder_isr, NULL);
    if (err != ESP_OK) goto fail_isr;
    err = gpio_isr_handler_add(HC_GPIO_EC11_B, encoder_isr, NULL);
    if (err != ESP_OK) goto fail_isr;
    err = gpio_set_intr_type(HC_GPIO_EC11_A, GPIO_INTR_ANYEDGE);
    if (err != ESP_OK) goto fail_isr;
    err = gpio_set_intr_type(HC_GPIO_EC11_B, GPIO_INTR_ANYEDGE);
    if (err != ESP_OK) goto fail_isr;
    return ESP_OK;

fail_isr:
    (void)gpio_isr_handler_remove(HC_GPIO_EC11_A);
    (void)gpio_isr_handler_remove(HC_GPIO_EC11_B);
    gpio_uninstall_isr_service();
fail_queue:
    vQueueDelete(s_rotation_queue);
    s_rotation_queue = NULL;
    return err;
}

bool hc_encoder_read_rotation(hc_encoder_rotation_event_t *event)
{
    return event && s_rotation_queue &&
           xQueueReceive(s_rotation_queue, event, 0) == pdTRUE;
}

uint8_t hc_encoder_poll_button(void)
{
    if (!s_rotation_queue) return 0;

    uint8_t events = 0;
    bool short_release = false;
    int64_t now_us = esp_timer_get_time();
    /* A canceled candidate can return UP without a debounced release event. */
    if (s_click_suppressed && !s_button_stable && !s_button_candidate &&
        now_us - s_candidate_since_us >= (int64_t)HC_ENCODER_BUTTON_DEBOUNCE_MS * 1000) {
        s_click_suppressed = false;
    }
    bool pressed = gpio_get_level(HC_GPIO_EC11_SWITCH) == 0;
    if (pressed != s_button_candidate) {
        s_button_candidate = pressed;
        s_candidate_since_us = now_us;
    }

    /* A trip disarms even an incompletely debounced press. Require a
     * stable release before any new power gesture, including raw bounce. */
    if (!s_button_armed && !s_button_candidate && !s_button_stable &&
        now_us - s_candidate_since_us >= (int64_t)HC_ENCODER_BUTTON_DEBOUNCE_MS * 1000)
        s_button_armed = true;

    if (s_button_candidate != s_button_stable &&
        now_us - s_candidate_since_us >= (int64_t)HC_ENCODER_BUTTON_DEBOUNCE_MS * 1000) {
        s_button_stable = s_button_candidate;
        if (!s_button_armed) {
            if (!s_button_stable) s_button_armed = true;
        } else if (s_button_stable) {
            s_press_since_us = now_us;
            s_gesture_started_us = s_candidate_since_us;
            s_long_fired = false;
            events |= HC_ENCODER_BUTTON_PRESS;
        } else {
            if (!s_long_fired &&
                s_candidate_since_us - s_press_since_us >= (int64_t)HC_ENCODER_LONG_PRESS_MS * 1000) {
                events |= HC_ENCODER_POWER_TOGGLE;
            }
            short_release = !s_long_fired && !(events & HC_ENCODER_POWER_TOGGLE);
            events |= HC_ENCODER_BUTTON_RELEASE;
            s_long_fired = false;
        }
    }

    if (s_button_armed && s_button_stable && s_button_candidate && !s_long_fired &&
        now_us - s_press_since_us >= (int64_t)HC_ENCODER_LONG_PRESS_MS * 1000) {
        events |= HC_ENCODER_POWER_TOGGLE;
        s_long_fired = true;
    }

    if (events & HC_ENCODER_POWER_TOGGLE) {
        s_click_pending = false;
        s_second_press = false;
    } else if ((events & HC_ENCODER_BUTTON_PRESS) && !s_click_suppressed && s_click_pending) {
        if (now_us <= s_click_deadline_us) {
            s_second_press = true;
        } else {
            events |= HC_ENCODER_SINGLE_CLICK;
            s_click_pending = false;
        }
    }

    if (events & HC_ENCODER_BUTTON_RELEASE) {
        if (s_click_suppressed) {
            s_click_suppressed = false;
        } else if (short_release) {
            if (s_second_press) {
                events |= HC_ENCODER_DOUBLE_CLICK;
                s_click_pending = false;
                s_second_press = false;
            } else {
                s_click_pending = true;
                s_click_deadline_us = now_us + (int64_t)HC_ENCODER_DOUBLE_CLICK_MS * 1000;
            }
        }
    }
    if (s_click_pending && !s_second_press && now_us >= s_click_deadline_us) {
        events |= HC_ENCODER_SINGLE_CLICK;
        s_click_pending = false;
    }
    return events;
}

void hc_encoder_cancel_clicks(void)
{
    s_click_pending = false;
    s_second_press = false;
    if (s_button_armed && (s_button_stable || s_button_candidate)) {
        s_click_suppressed = true;
    }
    s_click_deadline_us = 0;
}

uint32_t hc_encoder_take_dropped_events(void)
{
    portENTER_CRITICAL(&s_drop_lock);
    uint32_t count = s_dropped_events;
    s_dropped_events = 0;
    portEXIT_CRITICAL(&s_drop_lock);
    return count;
}

int64_t hc_encoder_gesture_start_us(void)
{
    return s_gesture_started_us;
}

void hc_encoder_rearm_after_trip(void)
{
    if (!s_rotation_queue) return;
    /* Input only; do not touch ISR-owned AB accumulation/queue. */
    s_button_armed = false;
    s_button_candidate = s_button_stable = gpio_get_level(HC_GPIO_EC11_SWITCH) == 0;
    s_candidate_since_us = esp_timer_get_time();
    s_gesture_started_us = -1;
    s_long_fired = false;
    s_click_pending = s_second_press = s_click_suppressed = false;
    s_click_deadline_us = 0;
}
