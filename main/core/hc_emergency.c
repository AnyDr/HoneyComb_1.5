#include "hc_emergency.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "hc_tasks.h"

static SemaphoreHandle_t s_emergency_mutex;
static hc_emergency_state_t s_emergency;

bool hc_emergency_init(void)
{
    s_emergency_mutex = xSemaphoreCreateMutex();
    if (s_emergency_mutex == NULL) {
        return false;
    }
    s_emergency.latched = false;
    s_emergency.generation = 0;
    s_emergency.timestamp_us = esp_timer_get_time();
    s_emergency.reason = HC_EMERGENCY_NONE;
    return true;
}

bool hc_emergency_publish(hc_emergency_reason_t reason)
{
    bool newly_latched = false;
    if (s_emergency_mutex == NULL ||
        xSemaphoreTake(s_emergency_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    if (!s_emergency.latched) {
        s_emergency.latched = true;
        s_emergency.generation++;
        s_emergency.timestamp_us = esp_timer_get_time();
        s_emergency.reason = reason;
        newly_latched = true;
    }
    xSemaphoreGive(s_emergency_mutex);
    if (newly_latched) {
        TaskHandle_t control = hc_tasks_get_control_handle();
        if (control != NULL) {
            xTaskNotify(control, (1U << 1), eSetBits);
        }
    }
    return true;
}

bool hc_emergency_get(hc_emergency_state_t *copy)
{
    if (copy == NULL || s_emergency_mutex == NULL ||
        xSemaphoreTake(s_emergency_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    *copy = s_emergency;
    xSemaphoreGive(s_emergency_mutex);
    return true;
}
