#ifndef HC_DS18B20_H
#define HC_DS18B20_H

#include "hc_types.h"
#include "esp_err.h"
#include "temperature_sensor_config.h"

#if HC_TEMPERATURE_ENABLED
typedef struct {
    esp_err_t error;
    hc_ds18b20_status_t status;
    int16_t temperature_q4;
    int64_t sampled_us;
    int64_t completed_us;
} hc_ds18b20_result_t;

/* Exclusive HC_Telemetry owner of UART2/GPIO23, including SDK mutexes.
 * Initialize on Core 0 so zero-wait RX and its ISR share a core.
 * No extra task, application lock, RMT channel or conversion wait.
 * Init may be retried after failure; retained SDK resources are reused. */
esp_err_t hc_ds18b20_init(void);
esp_err_t hc_ds18b20_start(int64_t now_us);
/* One bounded transport progression; true consumes one completed result.
 * out_result is untouched while pending. Initialization never samples. */
bool hc_ds18b20_service(int64_t now_us, hc_ds18b20_result_t *out_result);
#endif

#endif
