"""M03.D.2 host tests of actual transport, admission and Render with SDK mocks.

Run: python -B verification/test_transport.py --cc gcc
No physical SPI/TX. Positive permission is injected only in the C fixture.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

HEADERS = {
    "esp_err.h": """#pragma once
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL (-1)
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_TIMEOUT 0x107
const char *esp_err_to_name(esp_err_t err);
""",
    "sdkconfig.h": "#pragma once\n#define CONFIG_IDF_TARGET_ESP32 1\n#define CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ 160\n",
    "driver/gpio.h": """#pragma once
#include <stdint.h>
#define SOC_GPIO_VALID_GPIO_MASK UINT64_MAX
#define SOC_GPIO_VALID_OUTPUT_GPIO_MASK (~(UINT64_C(0x3f) << 34))
#define GPIO_IS_VALID_OUTPUT_GPIO(p) ((SOC_GPIO_VALID_OUTPUT_GPIO_MASK & (UINT64_C(1) << (p))) != 0)
int gpio_set_level(int pin, uint32_t level);
""",
    "driver/spi_common.h": """#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#define SPI2_HOST 1
#define SPI_DMA_CH_AUTO 3
#define ESP_INTR_CPU_AFFINITY_1 2
typedef struct {
    int mosi_io_num, miso_io_num, sclk_io_num, quadwp_io_num, quadhd_io_num;
    int data4_io_num, data5_io_num, data6_io_num, data7_io_num;
    bool data_io_default_level;
    int max_transfer_sz;
    uint32_t flags;
    int isr_cpu_id, intr_flags;
} spi_bus_config_t;
esp_err_t spi_bus_initialize(int host, const spi_bus_config_t *bus, int dma);
esp_err_t spi_bus_free(int host);
void *spi_bus_dma_memory_alloc(int host, size_t size, uint32_t caps);
""",
    "driver/spi_master.h": """#pragma once
#include "spi_common.h"
#include "freertos/FreeRTOS.h"
#define SPI_CLK_SRC_APB 1
#define SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL (1U << 11)
typedef void *spi_device_handle_t;
typedef struct spi_transaction_t spi_transaction_t;
typedef struct {
    uint8_t command_bits, address_bits, dummy_bits, mode;
    int clock_source, clock_speed_hz, spics_io_num, queue_size;
    uint32_t flags;
    void (*post_cb)(spi_transaction_t *);
} spi_device_interface_config_t;
struct spi_transaction_t {
    uint32_t flags;
    size_t length, rxlength;
    const void *tx_buffer;
    void *rx_buffer;
};
esp_err_t spi_bus_add_device(int host, const spi_device_interface_config_t *cfg, spi_device_handle_t *out);
esp_err_t spi_bus_remove_device(spi_device_handle_t device);
esp_err_t spi_bus_get_max_transaction_len(int host, size_t *out);
esp_err_t spi_device_get_actual_freq(spi_device_handle_t device, int *out);
esp_err_t spi_device_queue_trans(spi_device_handle_t device, spi_transaction_t *trans, TickType_t wait);
esp_err_t spi_device_get_trans_result(spi_device_handle_t device, spi_transaction_t **trans, TickType_t wait);
""",
    "esp_heap_caps.h": """#pragma once
#include <stddef.h>
#include <stdint.h>
#define MALLOC_CAP_INTERNAL 1U
#define MALLOC_CAP_8BIT 2U
#define MALLOC_CAP_DMA 4U
size_t heap_caps_get_free_size(uint32_t caps);
void heap_caps_free(void *ptr);
""",
    "esp_memory_utils.h": """#pragma once
#include <stdbool.h>
bool esp_ptr_internal(const void *p);
bool esp_ptr_dma_capable(const void *p);
""",
    "esp_log.h": """#pragma once
#include "esp_err.h"
void mock_log(const char *tag, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define ESP_LOGE(...) mock_log(__VA_ARGS__)
#define ESP_LOGI(...) mock_log(__VA_ARGS__)
#define ESP_LOGW(...) mock_log(__VA_ARGS__)
""",
    "esp_task_wdt.h": """#pragma once
#include "esp_err.h"
#include "freertos/task.h"
esp_err_t esp_task_wdt_add(TaskHandle_t task);
esp_err_t esp_task_wdt_status(TaskHandle_t task);
esp_err_t esp_task_wdt_reset(void);
""",
    "esp_timer.h": """#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef void *esp_timer_handle_t;
typedef enum { ESP_TIMER_TASK } esp_timer_dispatch_t;
typedef struct { void (*callback)(void *); void *arg; esp_timer_dispatch_t dispatch_method; const char *name; } esp_timer_create_args_t;
int64_t esp_timer_get_time(void);
esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out);
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t timeout_us);
esp_err_t esp_timer_stop(esp_timer_handle_t timer);
esp_err_t esp_timer_delete(esp_timer_handle_t timer);
""",
    "freertos/FreeRTOS.h": """#pragma once
#include <stddef.h> /* Matches ESP-IDF 5.5.1 FreeRTOS.h. */
#include <stdint.h>
#include "sdkconfig.h"
#define configNUMBER_OF_CORES 2
#define configTICK_RATE_HZ 100
#define configMAX_PRIORITIES 25
typedef uint32_t StackType_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define pdFALSE 0
#define pdTRUE 1
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(ms) ((TickType_t)((ms) / 10U))
int xPortGetCoreID(void);
void mock_enter(portMUX_TYPE *lock);
void mock_exit(portMUX_TYPE *lock);
#define portENTER_CRITICAL(lock) mock_enter(lock)
#define portEXIT_CRITICAL(lock) mock_exit(lock)
#define portYIELD_FROM_ISR() ((void)0)
""",
    "freertos/queue.h": """#pragma once
#include <stddef.h>
#include "FreeRTOS.h"
typedef void *QueueHandle_t;
QueueHandle_t xQueueCreate(UBaseType_t count, UBaseType_t size);
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *value);
BaseType_t xQueuePeek(QueueHandle_t q, void *value, TickType_t wait);
BaseType_t xQueueSend(QueueHandle_t q, const void *value, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *value, TickType_t wait);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q);
""",
    "freertos/semphr.h": """#pragma once
#include "FreeRTOS.h"
typedef void *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem);
""",
    "freertos/task.h": """#pragma once
#include "FreeRTOS.h"
typedef void *TaskHandle_t;
typedef enum { eRunning } eTaskState;
typedef enum { eSetBits } eNotifyAction;
TaskHandle_t xTaskGetCurrentTaskHandle(void);
void vTaskSuspend(TaskHandle_t task);
void vTaskDelay(TickType_t ticks);
BaseType_t xTaskNotifyWaitIndexed(UBaseType_t index, uint32_t clear_on_entry, uint32_t clear_on_exit,
                                 uint32_t *value, TickType_t wait);
BaseType_t xTaskNotifyIndexed(TaskHandle_t task, UBaseType_t index, uint32_t bits, eNotifyAction action);
BaseType_t xTaskNotifyIndexedFromISR(TaskHandle_t task, UBaseType_t index, uint32_t bits, eNotifyAction action, BaseType_t *woken);
""",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    main_dir = root / "main"
    with tempfile.TemporaryDirectory() as directory:
        fixture = Path(directory)
        for path, content in HEADERS.items():
            target = fixture / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8")
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-DHC_DIAG_ENCODER_COMMANDS_ENABLED=0"]
        for path in (fixture, main_dir / "config", main_dir / "render", main_dir / "transport", main_dir / "core", main_dir / "telemetry", main_dir / "input", main_dir, main_dir / "geometry", main_dir / "animations"):
            command.extend(["-I", str(path)])
        sources = [main_dir / "transport/hc_led_transport.c", main_dir / "render/hc_led_render.c",
                   main_dir / "transport/hc_led_encoder.c", main_dir / "render/hc_led_frame.c", main_dir / "render/hc_render_schedule.c",
                   main_dir / "geometry/led_geometry.c",
                   *[main_dir / "animations" / name for name in ("animation_registry.c", "animation_engine.c", "static_white.c", "rainbow_wave.c", "system_transition.c",
                    "night_sky.c", "flame.c", "red_alert.c", "three_bodies.c", "waterfall.c", "lava_lamp.c", "chaos.c", "aurora.c", "ripple.c", "eclipse.c", "hex_pulse.c", "meteor.c", "matrix.c", "progressive_fill.c", "fire_simulation.c", "procedural_effects.c")],
                   root / "verification/transport_test.c"]
        for count in (1, 2):
            binary = fixture / f"transport_{count}.exe"
            subprocess.run(command + [f"-DHC_LED_DMA_BUFFER_COUNT={count}"] +
                           [str(p) for p in sources] + ["-o", str(binary)], check=True)
            for scenario in [*range(55), 99, 100, 101, 102, 103]:
                subprocess.run([str(binary), str(scenario)], check=True)
        print("PASS: 120 normal host scenarios, including production and stateful Fire ownership")
        for count in (1, 2):
            binary = fixture / f"headless_{count}.exe"
            subprocess.run(command + [f"-DHC_LED_DMA_BUFFER_COUNT={count}",
                                      "-DHC_DIAG_TEST_HEADLESS_RENDER=1"] +
                           [str(p) for p in sources] + ["-o", str(binary)], check=True)
            for scenario in range(55, 62):
                subprocess.run([str(binary), str(scenario)], check=True)
        print("PASS: 14 headless scenarios, including 300-slot full payload verification per buffer mode")
        for count in (1, 2):
            binary = fixture / f"black_{count}.exe"
            subprocess.run(command + [f"-DHC_LED_DMA_BUFFER_COUNT={count}",
                                      "-DHC_DIAG_TEST_BLACK_FRAME_TX=1", "-ffunction-sections", "-fdata-sections",
                                      "-I", str(main_dir / "diagnostics"), "-Wl,--gc-sections"] +
                           [str(p) for p in sources + [main_dir / "core/hc_task_entries.c", main_dir / "core/hc_power.c"]] +
                           ["-o", str(binary)], check=True)
            for scenario in range(62, 79):
                subprocess.run([str(binary), str(scenario)], check=True)
        print("PASS: 34 Black Frame cases through actual Control entry, admission, Render and transport")
        for count in (1, 2):
            binary = fixture / f"static_{count}.exe"
            subprocess.run(command + [f"-DHC_LED_DMA_BUFFER_COUNT={count}",
                                      "-DHC_DIAG_TEST_STATIC_DIRTY=1", "-ffunction-sections", "-fdata-sections",
                                      "-I", str(main_dir / "diagnostics"), "-Wl,--gc-sections"] +
                           [str(p) for p in sources + [main_dir / "core/hc_task_entries.c", main_dir / "core/hc_power.c"]] +
                           ["-o", str(binary)], check=True)
            for scenario in range(79, 96):
                subprocess.run([str(binary), str(scenario)], check=True)
        print("PASS: 34 Static Dirty-only cases through actual Control entry, admission, Render and transport")
        for count in (1, 2):
            binary = fixture / f"dynamic_{count}.exe"
            subprocess.run(command + [f"-DHC_LED_DMA_BUFFER_COUNT={count}",
                                      "-DHC_DIAG_TEST_DYNAMIC_30FPS=1"] +
                           [str(p) for p in sources] + ["-o", str(binary)], check=True)
            for scenario in range(96, 99):
                subprocess.run([str(binary), str(scenario)], check=True)
        print("PASS: 6 dynamic grant/Render scenarios (nominal, revoke, timeout)")
        binary = fixture / "schedule.exe"
        subprocess.run(command + [str(main_dir / "render/hc_render_schedule.c"),
                                  str(root / "verification/schedule_test.c"), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
        binary = fixture / "snapshot.exe"
        subprocess.run(command + [str(main_dir / "core/hc_snapshots.c"),
                                  str(root / "verification/render_snapshot_test.c"), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
