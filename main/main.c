#include <stdbool.h>
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "board_config.h"
#include "task_config.h"
#include "resource_config.h"
#include "led_transport_config.h"
#include "system_monitor_config.h"
#include "temperature_sensor_config.h"
#include "current_sensor_config.h"
#include "energy_config.h"
#include "safety_config.h"
#include "control_config.h"
#include "power_config.h"
#include "system_transition_config.h"
#include "animation_config.h"
#include "input_config.h"
#include "communication_config.h"
#include "hc_bootstrap.h"
#include "sdkconfig.h"

/* Fail the target build if retained generated settings contradict the
 * approved watchdog configuration; sdkconfig.defaults is not an override. */
#if !CONFIG_ESP_INT_WDT || !CONFIG_ESP_INT_WDT_CHECK_CPU1 || \
    !CONFIG_ESP_TASK_WDT_EN || !CONFIG_ESP_TASK_WDT_INIT || \
    !CONFIG_ESP_TASK_WDT_PANIC || !CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0 || \
    !CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1
#error "M05.D requires IWDT on both cores, TWDT panic and both idle subscriptions"
#endif
_Static_assert(CONFIG_ESP_INT_WDT_TIMEOUT_MS == 300 && CONFIG_ESP_TASK_WDT_TIMEOUT_S == 5,
    "Effective watchdog timeouts differ from approved M05.D defaults");

#if HC_SYS_MONITOR_ENABLED && HC_SYS_MONITOR_INIT_MEMORY
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

static const char *const TAG = "HC_BOOT";

static void report_inactive_command(const char *signal, int pin, const char *level,
                                    esp_err_t preload, esp_err_t output,
                                    esp_err_t retain)
{
    if (preload == ESP_OK && output == ESP_OK && retain == ESP_OK) {
        ESP_LOGI(TAG, "%s=%s commanded on GPIO%d (not electrically verified)",
                 signal, level, pin);
    } else {
        ESP_LOGE(TAG, "%s GPIO%d initialization FAILED: preload=%s output=%s retain=%s",
                 signal, pin, esp_err_to_name(preload),
                 preload == ESP_OK ? esp_err_to_name(output) : "SKIPPED",
                 esp_err_to_name(retain));
    }
}

void app_main(void)
{
    /* Earliest application operations: preload both inactive output latches.
     * In ESP-IDF 5.5.1 gpio_set_level() writes the latch without enabling output;
     * gpio_config() enables output without replacing that latched value.
     * ROM/reset/bootloader electrical behavior is outside this guarantee.
     */
    const esp_err_t gate_preload = gpio_set_level(HC_GPIO_MOSFET_GATE,
                                                 HC_MOSFET_INACTIVE_LEVEL);
    const esp_err_t oe_preload = gpio_set_level(HC_GPIO_LEVEL_SHIFTER_OE,
                                               HC_LEVEL_SHIFTER_INACTIVE_LEVEL);

    const gpio_config_t gate_output = {
        .pin_bit_mask = HC_GPIO_BIT(HC_GPIO_MOSFET_GATE),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    const gpio_config_t oe_output = {
        .pin_bit_mask = HC_GPIO_BIT(HC_GPIO_LEVEL_SHIFTER_OE),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    /* Handle each signal independently. If its preload failed, do not enable
     * its output driver with an unknown latch. Still attempt the other signal.
     */
    esp_err_t gate_config = ESP_ERR_INVALID_STATE;
    esp_err_t oe_config = ESP_ERR_INVALID_STATE;
    if (gate_preload == ESP_OK) {
        gate_config = gpio_config(&gate_output);
    }
    if (oe_preload == ESP_OK) {
        oe_config = gpio_config(&oe_output);
    }

    /* Best effort to retain BOTH inactive commands, including failure paths.
     * No first-error abort, active level, output toggle or automatic retry loop.
     */
    const esp_err_t gate_retain = gpio_set_level(HC_GPIO_MOSFET_GATE,
                                                HC_MOSFET_INACTIVE_LEVEL);
    const esp_err_t oe_retain = gpio_set_level(HC_GPIO_LEVEL_SHIFTER_OE,
                                              HC_LEVEL_SHIFTER_INACTIVE_LEVEL);
    const bool gpio_commands_ok =
        gate_preload == ESP_OK && gate_config == ESP_OK && gate_retain == ESP_OK &&
        oe_preload == ESP_OK && oe_config == ESP_OK && oe_retain == ESP_OK;

    ESP_LOGI(TAG, "HoneyComb V%s", esp_app_get_description()->version);
    ESP_LOGI(TAG, "SYSTEM CONTROL / BOOT TX LOCKED | Reset reason=%d", (int)esp_reset_reason());
    report_inactive_command("Gate", HC_GPIO_MOSFET_GATE, "LOW",
                            gate_preload, gate_config, gate_retain);
    report_inactive_command("/OE", HC_GPIO_LEVEL_SHIFTER_OE, "HIGH",
                            oe_preload, oe_config, oe_retain);
    ESP_LOGI(TAG, "DIAG Monitor=%d PeriodicLog=%d InitMemory=%d TaskDetails=%d ReportProfiling=%d; HeadlessRender=%d BlackFrameTX=%d StaticDirty=%d Dynamic30FPS=%d",
             HC_SYS_MONITOR_ENABLED, HC_SYS_MONITOR_LOG_ENABLED, HC_SYS_MONITOR_INIT_MEMORY,
             HC_SYS_MONITOR_TASK_DETAILS, HC_SYS_MONITOR_PROFILING, HC_DIAG_TEST_HEADLESS_RENDER,
             HC_DIAG_TEST_BLACK_FRAME_TX, HC_DIAG_TEST_STATIC_DIRTY, HC_DIAG_TEST_DYNAMIC_30FPS);
    ESP_LOGI(TAG, "DIAG views System=%d Control=%d Commands=%d Power=%d Presentation=%d Render=%d Telemetry=%d Safety=%d Input=%d Communication=%d IPC=%d",
             HC_DIAG_SYSTEM_ENABLED, HC_DIAG_CONTROL_ENABLED, HC_DIAG_COMMANDS_ENABLED,
             HC_DIAG_POWER_ENABLED, HC_DIAG_PRESENTATION_ENABLED, HC_DIAG_RENDER_TRANSPORT_ENABLED,
             HC_DIAG_TELEMETRY_ENABLED, HC_DIAG_SAFETY_ENABLED, HC_DIAG_INPUT_AUDIO_ENABLED,
             HC_DIAG_COMMUNICATION_ENABLED, HC_DIAG_IPC_ENABLED);
    ESP_LOGI(TAG, "DIAG sensors Current=%d Temperature=%d", HC_CURRENT_ENABLED, HC_TEMPERATURE_ENABLED);
    ESP_LOGI(TAG, "Energy Meter RAM-only; PSU Model qualified=%d", HC_PSU_MODEL_QUALIFIED);
    ESP_LOGI(TAG, "WDT effective IWDT=%dms both cores; TWDT=%ds panic=%d idle CPU0/1=%d/%d",
        CONFIG_ESP_INT_WDT_TIMEOUT_MS, CONFIG_ESP_TASK_WDT_TIMEOUT_S, CONFIG_ESP_TASK_WDT_PANIC,
        CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0, CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1);
    ESP_LOGI(TAG, "DIAG EncoderCommands=%d (requires Monitor)", HC_DIAG_ENCODER_COMMANDS_ENABLED);
    ESP_LOGW(TAG, "Qualification pending: electrical protection, PSU model, animation performance/visual review and ESP-NOW");
    ESP_LOGI(TAG, "Boot TX locked; functional power state reported by its owner");
#if HC_DIAG_TEST_BLACK_FRAME_TX
    ESP_LOGW(TAG, "BlackFrameTX=1: isolated one-shot diagnostic after RELEASE; LED power/DATA must be disconnected");
#elif HC_DIAG_TEST_STATIC_DIRTY
    ESP_LOGW(TAG, "StaticDirty=1: isolated finite TX diagnostic after RELEASE; LED power/DATA must be disconnected");
#elif HC_DIAG_TEST_DYNAMIC_30FPS
    ESP_LOGW(TAG, "Dynamic30FPS=1: isolated 60 s TX diagnostic after RELEASE; LED power/DATA must be disconnected");
#endif
    if (gpio_commands_ok) {
        ESP_LOGI(TAG, "Inactive GPIO commands accepted; starting System Control");
    } else {
        ESP_LOGE(TAG, "FOUNDATION_ONLY / GPIO_INIT_FAILED; electrical state unknown");
    }

    if (!hc_bootstrap_start(gpio_commands_ok)) {
        ESP_LOGE(TAG, "FOUNDATION_ONLY / STARTUP_FAILED");
        ESP_LOGW(TAG, "LED activation prohibited");
        return;
    }

#if HC_SYS_MONITOR_ENABLED && HC_SYS_MONITOR_INIT_MEMORY
    /* One boot measurement, before the SDK deletes main. IDF HWM is in bytes. */
    const UBaseType_t main_hwm = uxTaskGetStackHighWaterMark(NULL);
    ESP_LOGI(TAG, "MAIN STACK HWM=%u B configured=%u B",
             (unsigned)main_hwm, (unsigned)CONFIG_ESP_MAIN_TASK_STACK_SIZE);
#endif

    /* app_main returns after successful foundation initialization. */
}
