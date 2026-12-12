"""Exercise the actual framebuffer/encoder with a native C11 compiler.

Run: python -B verification/test_encoder.py --cc gcc
Only SDK headers are mocked; project configuration is used as tracked.
This does not initialize SPI or qualify timing on ESP32.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc", help="Native C11 compiler")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    main_dir = root / "main"
    with tempfile.TemporaryDirectory() as directory:
        fixture = Path(directory)
        (fixture / "driver").mkdir()
        headers = {
            "esp_err.h": "#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_ERR_INVALID_ARG 0x102\n",
            "sdkconfig.h": "#pragma once\n#define CONFIG_IDF_TARGET_ESP32 1\n",
            "driver/gpio.h": "#pragma once\n#include <stdint.h>\n#define SOC_GPIO_VALID_GPIO_MASK UINT64_MAX\n#define SOC_GPIO_VALID_OUTPUT_GPIO_MASK (~(UINT64_C(0x3f) << 34))\n#define GPIO_IS_VALID_OUTPUT_GPIO(p) ((SOC_GPIO_VALID_OUTPUT_GPIO_MASK & (UINT64_C(1) << (p))) != 0)\n",
            "driver/spi_common.h": "#pragma once\n#define SPI2_HOST 1\n#define SPI_DMA_CH_AUTO 3\n#define ESP_INTR_CPU_AFFINITY_1 2\n",
        }
        for path, content in headers.items():
            (fixture / path).write_text(content, encoding="utf-8")
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "render", main_dir / "transport"):
            command.extend(["-I", str(path)])
        sources = [str(main_dir / "render/hc_led_frame.c"),
                   str(main_dir / "transport/hc_led_encoder.c"),
                   str(root / "verification/encoder_test.c")]
        for swap in (0, 1):
            binary = fixture / f"encoder_{swap}.exe"
            subprocess.run(command + [f"-DHC_LED_SWAP_RG={swap}"] + sources +
                           ["-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
        invalid = subprocess.run(command + ["-DHC_LED_SWAP_RG=2", "-c", sources[1],
                                            "-o", str(fixture / "invalid.o")],
                                 capture_output=True, text=True)
        if invalid.returncode == 0 or "HC_LED_SWAP_RG" not in invalid.stderr:
            raise RuntimeError("Invalid swap configuration was not explicitly rejected")
        print("PASS: invalid swap configuration rejected")


if __name__ == "__main__":
    main()
