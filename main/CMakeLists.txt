idf_component_register(
    SRCS
        "main.c"
        "core/hc_tasks.c"
        "core/hc_bootstrap.c"
        "core/hc_commands.c"
        "core/hc_snapshots.c"
        "core/hc_emergency.c"
        "core/hc_task_entries.c"
        "diagnostics/hc_system_monitor.c"
        "geometry/led_geometry.c"
        "render/hc_led_frame.c"
        "transport/hc_led_encoder.c"
    INCLUDE_DIRS "." "config" "core" "diagnostics" "geometry" "render" "transport"
    # SPI dependency supplies SDK types/constants for configuration checks only.
    PRIV_REQUIRES esp_driver_gpio esp_driver_spi esp_app_format esp_timer log heap esp_system
)
