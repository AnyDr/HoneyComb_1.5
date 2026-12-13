"""Native actual animation algorithms and lifecycle; no physical TX.

Run: python -B verification/test_animation.py --cc gcc
"""
import argparse
from pathlib import Path
import subprocess
import tempfile
from test_transport import HEADERS


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    main_dir = root / "main"
    with tempfile.TemporaryDirectory() as directory:
        fixture = Path(directory)
        for path in ("esp_err.h", "sdkconfig.h", "driver/gpio.h",
                     "freertos/FreeRTOS.h", "freertos/task.h"):
            target = fixture / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(HEADERS[path], encoding="utf-8")
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir, main_dir / "config", main_dir / "render",
                     main_dir / "animations", main_dir / "geometry", main_dir / "core"):
            command.extend(["-I", str(path)])
        sources = [main_dir / "geometry/led_geometry.c",
                   *[main_dir / "animations" / name for name in
                     ("animation_registry.c", "animation_engine.c", "static_white.c",
                      "rainbow_wave.c", "system_transition.c")],
                   root / "verification/animation_test.c"]
        binary = fixture / "animation.exe"
        subprocess.run(command + [str(p) for p in sources] + ["-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
        settings = fixture / "settings.exe"
        subprocess.run(command + [str(p) for p in sources[:-1]] +
                       [str(main_dir / "core/hc_settings.c"),
                        str(root / "verification/settings_test.c"), "-o", str(settings)], check=True)
        subprocess.run([str(settings)], check=True)


if __name__ == "__main__":
    main()
