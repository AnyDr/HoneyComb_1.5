#ifndef ESPNOW_SDK_MOCK_H
#define ESPNOW_SDK_MOCK_H
/* Test-only API double. Not an SDK ABI or timing model. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM 7
#define CONFIG_ESP_WIFI_TASK_PINNED_TO_CORE_0 1
#define CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM 32
#define CONFIG_BT_ENABLED 0

typedef int esp_err_t;
enum { ESP_OK = 0, ESP_ERR_INVALID_ARG = 1, ESP_ERR_INVALID_STATE,
       ESP_ERR_NO_MEM, ESP_ERR_TIMEOUT, ESP_ERR_ESPNOW_NO_MEM,
       MOCK_FAILURE, ESP_ERR_ESPNOW_INTERNAL };
#define ESP_NOW_ETH_ALEN 6
#define ESP_NOW_KEY_LEN 16
#define ESP_NOW_MAX_TOTAL_PEER_NUM 20
#define ESP_NOW_MAX_DATA_LEN 250
typedef enum { WIFI_IF_STA, WIFI_IF_AP } wifi_interface_t;
typedef enum { WIFI_MODE_STA, WIFI_MODE_AP } wifi_mode_t;
typedef enum { WIFI_BW_HT20, WIFI_BW_HT40 } wifi_bandwidth_t;
typedef enum { WIFI_PS_NONE, WIFI_PS_MIN_MODEM } wifi_ps_type_t;
typedef enum { WIFI_SECOND_CHAN_NONE, WIFI_SECOND_CHAN_ABOVE } wifi_second_chan_t;
typedef enum { WIFI_STORAGE_RAM, WIFI_STORAGE_FLASH } wifi_storage_t;
typedef struct { int nvs_enable; bool sta_disconnected_pm; } wifi_init_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() { .nvs_enable = 1, .sta_disconnected_pm = true }
typedef struct { int8_t rssi; } wifi_pkt_rx_ctrl_t;
typedef struct {
    uint8_t *src_addr, *des_addr;
    wifi_pkt_rx_ctrl_t *rx_ctrl;
} esp_now_recv_info_t;
typedef struct {
    uint8_t *des_addr, *src_addr;
    wifi_interface_t ifidx;
} esp_now_send_info_t;
typedef enum { ESP_NOW_SEND_SUCCESS, ESP_NOW_SEND_FAIL } esp_now_send_status_t;
typedef void (*esp_now_recv_cb_t)(const esp_now_recv_info_t *, const uint8_t *, int);
typedef void (*esp_now_send_cb_t)(const esp_now_send_info_t *, esp_now_send_status_t);
typedef struct {
    uint8_t peer_addr[6], lmk[16], channel;
    wifi_interface_t ifidx;
    bool encrypt;
    void *priv;
} esp_now_peer_info_t;
typedef struct { int total_num, encrypt_num; } esp_now_peer_num_t;
typedef unsigned UBaseType_t;
typedef int BaseType_t, portMUX_TYPE;
typedef void *TaskHandle_t;
typedef struct {
    unsigned depth, item, read, count;
    uint8_t *storage;
} StaticQueue_t;
typedef StaticQueue_t *QueueHandle_t;
#define portMUX_INITIALIZER_UNLOCKED 0
#define pdPASS 1
#define MALLOC_CAP_INTERNAL 1U
#define MALLOC_CAP_8BIT 2U
#define MALLOC_CAP_DMA 4U

void portENTER_CRITICAL(portMUX_TYPE *);
void portEXIT_CRITICAL(portMUX_TYPE *);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
BaseType_t xTaskNotifyGive(TaskHandle_t);
QueueHandle_t xQueueCreateStatic(UBaseType_t, UBaseType_t, uint8_t *, StaticQueue_t *);
BaseType_t xQueueSend(QueueHandle_t, const void *, unsigned);
BaseType_t xQueueReceive(QueueHandle_t, void *, unsigned);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t);
int64_t esp_timer_get_time(void);
size_t heap_caps_get_free_size(uint32_t);
esp_err_t nvs_flash_init(void);
esp_err_t esp_netif_init(void);
esp_err_t esp_event_loop_create_default(void);
esp_err_t esp_wifi_init(const wifi_init_config_t *);
esp_err_t esp_wifi_set_storage(wifi_storage_t);
esp_err_t esp_wifi_set_mode(wifi_mode_t);
esp_err_t esp_wifi_set_country_code(const char *, bool);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_set_bandwidth(wifi_interface_t, wifi_bandwidth_t);
esp_err_t esp_wifi_set_ps(wifi_ps_type_t);
esp_err_t esp_wifi_set_channel(uint8_t, wifi_second_chan_t);
esp_err_t esp_wifi_get_mode(wifi_mode_t *);
esp_err_t esp_wifi_get_bandwidth(wifi_interface_t, wifi_bandwidth_t *);
esp_err_t esp_wifi_get_ps(wifi_ps_type_t *);
esp_err_t esp_wifi_get_channel(uint8_t *, wifi_second_chan_t *);
esp_err_t esp_wifi_get_country_code(char *);
esp_err_t esp_wifi_get_mac(wifi_interface_t, uint8_t *);
esp_err_t esp_now_init(void);
esp_err_t esp_now_get_version(uint32_t *);
esp_err_t esp_now_set_pmk(const uint8_t *);
esp_err_t esp_now_add_peer(const esp_now_peer_info_t *);
esp_err_t esp_now_get_peer_num(esp_now_peer_num_t *);
esp_err_t esp_now_register_recv_cb(esp_now_recv_cb_t);
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t);
esp_err_t esp_now_unregister_recv_cb(void);
esp_err_t esp_now_unregister_send_cb(void);
esp_err_t esp_now_deinit(void);
esp_err_t esp_wifi_stop(void);
esp_err_t esp_wifi_deinit(void);
esp_err_t esp_now_send(const uint8_t *, const uint8_t *, size_t);
#endif
