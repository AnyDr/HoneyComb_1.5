"""Native M08.B.3 transport contract tests with test-only SDK doubles.

Compiles the actual transport C source; no RF, real FreeRTOS or target ABI.
Requires GCC, ASan/UBSan and official Mbed TLS development headers/library.
"""
import os
from pathlib import Path
import subprocess
import tempfile


def main():
    root = Path(__file__).resolve().parents[1]
    verification = root / "verification"
    communication = root / "main/communication"
    with tempfile.TemporaryDirectory() as temp:
        tmp = Path(temp)
        for name in ("sdkconfig.h", "esp_err.h", "esp_event.h", "esp_heap_caps.h",
                     "esp_netif.h", "esp_now.h", "esp_timer.h", "esp_wifi.h",
                     "nvs_flash.h", "freertos/FreeRTOS.h", "freertos/queue.h",
                     "freertos/task.h"):
            p = tmp / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text('#include "espnow_sdk_mock.h"\n', encoding="ascii")
        binary = tmp / "espnow_test"
        subprocess.run(["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        "-fno-omit-frame-pointer", "-no-pie", "-I", str(tmp),
                        "-I", str(verification), "-I", str(communication),
                        "-I", str(root / "main/config"),
                        str(communication / "hc_espnow_transport.c"),
                        str(verification / "espnow_transport_test.c"),
                        "-lmbedcrypto", "-o", str(binary)], check=True)
        scenarios = [("nominal",)] + [
            (group, str(i)) for group, indices in (
                ("credentials", range(11)), ("init", range(1, 31)),
                ("readback", range(3)), ("fault", range(6)),
                ("cleanup", range(1, 6))) for i in indices]
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:halt_on_error=1",
                   UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
        for scenario in scenarios:
            subprocess.run([str(binary), *scenario], env=env, check=True)
    print(f"PASS: {len(scenarios)} transport SDK-double scenarios; RX/TX, init/cleanup and callback ownership")
    print("NOT RUN: target ABI, actual SDK, concurrency, RF, heap and timing qualification")


if __name__ == "__main__":
    main()
