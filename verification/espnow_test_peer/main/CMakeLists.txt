set(HC "${CMAKE_CURRENT_LIST_DIR}/../../../main")
idf_component_register(
    SRCS "main.c"
         "${HC}/communication/enp_codec.c"
         "${HC}/communication/enp_auth.c"
         "${HC}/communication/hc_espnow_transport.c"
         "${HC}/communication/hc_provisioning.c"
         "${HC}/communication/hc_enp_session.c"
    INCLUDE_DIRS "${HC}/communication" "${HC}/config"
    PRIV_REQUIRES esp_wifi esp_event esp_netif nvs_flash esp_timer esp_hw_support heap log mbedtls
)
