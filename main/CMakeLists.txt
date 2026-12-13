idf_component_register(
    SRCS
        "main.c"
        "core/hc_tasks.c"
        "core/hc_bootstrap.c"
        "core/hc_commands.c"
        "core/hc_snapshots.c"
        "core/hc_emergency.c"
        "core/hc_safety.c"
        "core/hc_task_entries.c"
        "diagnostics/hc_system_monitor.c"
        "geometry/led_geometry.c"
        "render/hc_led_frame.c"
        "transport/hc_led_encoder.c"
        "render/hc_led_render.c"
        "render/hc_render_schedule.c"
        "transport/hc_led_transport.c"
        "telemetry/hc_current_sensor.c"
        "telemetry/hc_ds18b20.c"
        "telemetry/hc_temperature_sensor.c"
        "telemetry/hc_energy_meter.c"
    INCLUDE_DIRS "." "config" "core" "diagnostics" "geometry" "render" "transport" "telemetry"
    PRIV_REQUIRES esp_adc esp_driver_gpio esp_driver_spi esp_driver_uart esp_app_format esp_timer log heap esp_system esp_hw_support
)
