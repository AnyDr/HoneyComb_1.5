idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "." "config"
    # SPI dependency supplies SDK types/constants for configuration checks only.
    PRIV_REQUIRES esp_driver_gpio esp_driver_spi esp_app_format log
)
