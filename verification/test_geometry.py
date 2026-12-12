"""Check generator reproducibility and actual C lookup using a host C11 compiler.

Run: python -B verification/test_geometry.py --cc gcc
The two mock headers isolate the lookup from ESP-IDF; target build is separate.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc", help="Native C11 compiler, not Xtensa cross-compiler")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    geometry = root / "main" / "geometry"
    subprocess.run([sys.executable, "-B", str(root / "tools/generate_led_geometry.py"),
                    "--check"], cwd=root, check=True)
    with tempfile.TemporaryDirectory() as directory:
        fixture = Path(directory)
        (fixture / "esp_err.h").write_text(
            "#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n"
            "#define ESP_ERR_INVALID_ARG 0x102\n", encoding="utf-8")
        (fixture / "board_config.h").write_text(
            "#pragma once\n#define HC_LED_PIXEL_COUNT 888U\n", encoding="utf-8")
        binary = fixture / "geometry_test.exe"
        subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-I", str(fixture), "-I", str(geometry),
                        str(geometry / "led_geometry.c"),
                        str(root / "verification/geometry_lookup_test.c"),
                        "-o", str(binary)], check=True)
        subprocess.run([str(binary), str(root / "docs/references/LED_Geometry_V1.0.csv")],
                       check=True)


if __name__ == "__main__":
    main()
