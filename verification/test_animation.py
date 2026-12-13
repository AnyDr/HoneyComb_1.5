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
                      "rainbow_wave.c", "system_transition.c",
                      "night_sky.c", "flame.c", "red_alert.c", "three_bodies.c", "waterfall.c", "lava_lamp.c", "chaos.c", "aurora.c", "ripple.c", "eclipse.c", "hex_pulse.c", "meteor.c", "matrix.c", "progressive_fill.c", "fire_simulation.c", "procedural_effects.c")],
                   root / "verification/animation_test.c"]
        profiles = [
            ("default", []),
            ("optional", ["-DHC_ENABLE_ECLIPSE=1", "-DHC_ENABLE_DIAG_PROGRESSIVE_FILL=1"]),
            ("baseline", ["-DHC_ENABLE_NIGHT_SKY=0", "-DHC_ENABLE_FLAME=0", "-DHC_ENABLE_RED_ALERT=0", "-DHC_ENABLE_THREE_BODIES=0", "-DHC_ENABLE_WATERFALL=0", "-DHC_ENABLE_LAVA_LAMP=0", "-DHC_ENABLE_CHAOS=0", "-DHC_ENABLE_AURORA=0", "-DHC_ENABLE_RIPPLE=0", "-DHC_ENABLE_HEX_PULSE=0", "-DHC_ENABLE_METEOR=0", "-DHC_ENABLE_MATRIX=0", "-DHC_ENABLE_FIRE_SIMULATION=0", "-DHC_ENABLE_SNOW_FALL=0", "-DHC_ENABLE_CONFETTI=0", "-DHC_ENABLE_HEXAGONAL_WAVES=0", "-DHC_ENABLE_GLITTER_RAINBOW=0"]),
            ("fire_layer_color", ["-DHC_ENABLE_NIGHT_SKY=0", "-DHC_ENABLE_FLAME=0", "-DHC_ENABLE_RED_ALERT=0", "-DHC_ENABLE_THREE_BODIES=0", "-DHC_ENABLE_WATERFALL=0", "-DHC_ENABLE_LAVA_LAMP=0", "-DHC_ENABLE_CHAOS=0", "-DHC_ENABLE_AURORA=0", "-DHC_ENABLE_RIPPLE=0", "-DHC_ENABLE_HEX_PULSE=0", "-DHC_ENABLE_METEOR=0", "-DHC_ENABLE_MATRIX=0", "-DHC_ENABLE_SNOW_FALL=0", "-DHC_ENABLE_CONFETTI=0", "-DHC_ENABLE_HEXAGONAL_WAVES=0", "-DHC_ENABLE_GLITTER_RAINBOW=0", "-DHC_FIRE_LAYER_COLOR_ENABLED=1"]),
            ("fire_single_layer", ["-DHC_ENABLE_NIGHT_SKY=0", "-DHC_ENABLE_FLAME=0", "-DHC_ENABLE_RED_ALERT=0", "-DHC_ENABLE_THREE_BODIES=0", "-DHC_ENABLE_WATERFALL=0", "-DHC_ENABLE_LAVA_LAMP=0", "-DHC_ENABLE_CHAOS=0", "-DHC_ENABLE_AURORA=0", "-DHC_ENABLE_RIPPLE=0", "-DHC_ENABLE_HEX_PULSE=0", "-DHC_ENABLE_METEOR=0", "-DHC_ENABLE_MATRIX=0", "-DHC_ENABLE_SNOW_FALL=0", "-DHC_ENABLE_CONFETTI=0", "-DHC_ENABLE_HEXAGONAL_WAVES=0", "-DHC_ENABLE_GLITTER_RAINBOW=0", "-DHC_FIRE_SINGLE_LAYER_ENABLED=1", "-DHC_FIRE_SINGLE_LAYER=6"]),
        ]
        for name, flags in profiles:
            binary = fixture / f"animation_{name}.exe"
            subprocess.run(command + flags + [str(p) for p in sources] + ["-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
        for flag in ["HC_ENABLE_NIGHT_SKY", "HC_ENABLE_FLAME", "HC_ENABLE_RED_ALERT", "HC_ENABLE_THREE_BODIES", "HC_ENABLE_WATERFALL", "HC_ENABLE_LAVA_LAMP", "HC_ENABLE_CHAOS", "HC_ENABLE_AURORA", "HC_ENABLE_RIPPLE", "HC_ENABLE_ECLIPSE", "HC_ENABLE_HEX_PULSE", "HC_ENABLE_METEOR", "HC_ENABLE_MATRIX", "HC_ENABLE_DIAG_PROGRESSIVE_FILL", "HC_ENABLE_FIRE_SIMULATION", "HC_ENABLE_SNOW_FALL", "HC_ENABLE_CONFETTI", "HC_ENABLE_HEXAGONAL_WAVES", "HC_ENABLE_GLITTER_RAINBOW"]:
            result = subprocess.run(command + [f"-D{flag}=2", "-fsyntax-only",
                                    str(main_dir / "animations/animation_registry.c")],
                                    capture_output=True, text=True)
            assert result.returncode != 0 and f"{flag} must be 0 or 1" in result.stderr
        for flags, message in [
            (["-DHC_FIRE_LAYER_COLOR_ENABLED=2"], "Fire visualization enables must be 0 or 1"),
            (["-DHC_FIRE_LAYER_COLOR_ENABLED=1", "-DHC_FIRE_SINGLE_LAYER_ENABLED=1"],
             "Select only one Fire visualization mode"),
            (["-DHC_FIRE_SINGLE_LAYER=7"], "HC_FIRE_SINGLE_LAYER must be 0..6"),
        ]:
            result = subprocess.run(command + flags + ["-fsyntax-only",
                                    str(main_dir / "animations/fire_simulation.c")],
                                    capture_output=True, text=True)
            assert result.returncode != 0 and message in result.stderr
        for name, flags in profiles[:3]:
            settings = fixture / f"settings_{name}.exe"
            subprocess.run(command + flags + [str(p) for p in sources[:-1]] +
                           [str(main_dir / "core/hc_settings.c"),
                            str(root / "verification/settings_test.c"), "-o", str(settings)], check=True)
            subprocess.run([str(settings)], check=True)


if __name__ == "__main__":
    main()
