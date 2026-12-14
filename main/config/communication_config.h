#ifndef HC_COMMUNICATION_CONFIG_H
#define HC_COMMUNICATION_CONFIG_H

#include "sdkconfig.h"
#include "enp_protocol.h"

/* M08.B.3: STANDARD only; physical peers, not logical ENP identities. */
#ifndef HC_COMMUNICATION_ENABLED
#define HC_COMMUNICATION_ENABLED 1
#endif
#define HC_COMM_SERVICE_MS 50U
#define HC_COMM_RX_BATCH 8U
_Static_assert(HC_COMMUNICATION_ENABLED == 0 || HC_COMMUNICATION_ENABLED == 1,
               "Communication enable must be boolean");
_Static_assert(HC_COMM_SERVICE_MS == 50 && HC_COMM_RX_BATCH == 8,
               "Approved Communication service limits changed");

#define HC_ESPNOW_COUNTRY_CODE "DE"
#define HC_ESPNOW_CHANNEL 6U
#define HC_ESPNOW_MAX_PEERS 6U
#define HC_ESPNOW_RX_DEPTH 8U
#define HC_ESPNOW_TX_DEPTH 8U
#define HC_ESPNOW_TX_TIMEOUT_US UINT64_C(250000)

_Static_assert(sizeof(HC_ESPNOW_COUNTRY_CODE) == 3, "ISO country code required");
_Static_assert(HC_ESPNOW_CHANNEL >= 1 && HC_ESPNOW_CHANNEL <= 13, "Invalid 2.4 GHz channel");
_Static_assert(HC_ESPNOW_MAX_PEERS == 6 && HC_ESPNOW_RX_DEPTH == 8 &&
               HC_ESPNOW_TX_DEPTH == 8 && ENP_STANDARD_MAX == 250,
               "Approved STANDARD resource limits changed");
_Static_assert(CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM >= HC_ESPNOW_MAX_PEERS,
               "Effective SDK encrypted peer capacity too small");
#if !defined(CONFIG_FREERTOS_UNICORE) || !CONFIG_FREERTOS_UNICORE
_Static_assert(CONFIG_ESP_WIFI_TASK_PINNED_TO_CORE_0 == 1, "Wi-Fi must run on CPU0");
#endif
_Static_assert(CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM > 0, "Unbounded Wi-Fi RX allocation");
#if defined(CONFIG_ESP_WIFI_STA_DISCONNECTED_PM_ENABLE) && CONFIG_ESP_WIFI_STA_DISCONNECTED_PM_ENABLE
#error "Disable STA disconnected power management in the effective SDK configuration"
#endif
#if defined(CONFIG_BT_ENABLED) && CONFIG_BT_ENABLED
#error "Bluetooth must remain disabled"
#endif

#endif
