"""Syntax/compile diagnostics for verification-only C3 entry; not a target Build."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HEADERS = {
    "esp_err.h": "#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_ERR_INVALID_STATE 0x103\n",
    "esp_now.h": "#pragma once\n#define ESP_ERR_ESPNOW_NO_MEM 0x3067\n",
    "esp_timer.h": "#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n",
    "esp_log.h": '#pragma once\nvoid fixture_log(const char*,const char*,...) __attribute__((format(printf,2,3)));\n#define ESP_LOGI fixture_log\n#define ESP_LOGW fixture_log\n#define ESP_LOGE fixture_log\n',
    "freertos/FreeRTOS.h": "#pragma once\n#include <stdint.h>\n#define pdMS_TO_TICKS(x) ((uint32_t)(x)/10u)\n",
    "freertos/task.h": "#pragma once\n#include <stdint.h>\nvoid vTaskDelay(uint32_t);\n",
}

def main():
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        for name, content in HEADERS.items():
            dest = tmp / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(content, encoding="utf-8")
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-fsyntax-only", "-I", str(tmp), "-I", str(ROOT/"main/communication"),
                        str(ROOT/"verification/espnow_test_peer/main/main.c")], check=True)
    print("PASS: verification-only Test Peer C syntax and shared API compile; NOT a target Build/RF test")

if __name__ == "__main__":
    main()
