"""M08.B.4 native bootstrap/registry/communication owner contract checks."""
from pathlib import Path
import subprocess
import tempfile
from test_transport import HEADERS

def main():
    root = Path(__file__).resolve().parents[1]
    main_dir = root / "main"
    headers = dict(HEADERS)
    headers["sdkconfig.h"] += ("\n#define CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM 7\n"
                              "#define CONFIG_ESP_WIFI_TASK_PINNED_TO_CORE_0 1\n"
                              "#define CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM 32\n")
    headers["freertos/task.h"] += """
typedef void (*TaskFunction_t)(void *);
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t entry, const char *name, uint32_t stack,
    void *param, UBaseType_t priority, TaskHandle_t *out, BaseType_t core);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);
"""
    headers["esp_app_desc.h"] = """#pragma once
#include <stdint.h>
typedef struct { char version[32]; uint8_t app_elf_sha256[32]; } esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
"""
    headers["freertos/event_groups.h"] = """#pragma once
#include "FreeRTOS.h"
typedef uint32_t EventBits_t;
typedef void *EventGroupHandle_t;
EventGroupHandle_t xEventGroupCreate(void);
EventBits_t xEventGroupSetBits(EventGroupHandle_t, EventBits_t);
EventBits_t xEventGroupWaitBits(EventGroupHandle_t, EventBits_t, BaseType_t, BaseType_t, TickType_t);
"""
    with tempfile.TemporaryDirectory() as temp:
        fixture = Path(temp)
        for path, content in headers.items():
            dest = fixture / path
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(content, encoding="utf-8")
        binary = fixture / "communication_test"
        command = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                   "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                   "-fno-omit-frame-pointer", "-no-pie", "-DHC_DIAG_ENCODER_COMMANDS_ENABLED=0"]
        for path in (fixture, main_dir / "config", main_dir / "core",
                     main_dir / "communication", main_dir / "diagnostics"):
            command += ["-I", str(path)]
        command += [str(main_dir / "core/hc_bootstrap.c"), str(main_dir / "core/hc_tasks.c"),
                    str(main_dir / "communication/hc_communication.c"),
                    str(main_dir / "communication/enp_codec.c"),
                    str(root / "verification/communication_test.c"), "-o", str(binary)]
        subprocess.run(command, check=True)
        for scenario in range(10):
            subprocess.run([str(binary), "boot", str(scenario)], check=True)
        for scenario in range(4):
            subprocess.run([str(binary), "service", str(scenario)], check=True)
        subprocess.run(command + ["-DHC_COMMUNICATION_ENABLED=0"], check=True)
        subprocess.run([str(binary), "boot", "0"], check=True)
        subprocess.run(command + ["-DHC_SYS_MONITOR_ENABLED=0"], check=True)
        subprocess.run([str(binary), "boot", "0"], check=True)
        for scenario in (0, 2):
            subprocess.run([str(binary), "service", str(scenario)], check=True)
        bad = subprocess.run(command + ["-DHC_COMMUNICATION_ENABLED=2"], capture_output=True, text=True)
        assert bad.returncode != 0 and "Communication enable must be boolean" in bad.stderr
    print("PASS: 18 Communication owner/bootstrap scenarios (including radio PREPARE, pre-RELEASE service rejection and PREPARE timeout ABORT) and invalid enable rejection")
    print("NOT RUN: actual task scheduling, SDK radio initialization, target ABI, RF and heap qualification")

if __name__ == "__main__":
    main()
