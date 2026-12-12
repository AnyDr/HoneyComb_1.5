#ifndef HC_LED_TRANSPORT_H
#define HC_LED_TRANSPORT_H

#include <stdbool.h>
#include "hc_led_encoder.h"
#include "hc_types.h"

/* HC_Render task only. One initialization attempt per boot; TX admission is closed in M03.D.1. */
esp_err_t hc_led_transport_init(void);
esp_err_t hc_led_transport_prepare(const hc_led_frame_t *frame, uint8_t brightness,
                                   size_t *out_slot);
esp_err_t hc_led_transport_discard(size_t slot);
/* Nonblocking submission, guarded by the common atomic admission. */
esp_err_t hc_led_transport_submit(size_t slot);

typedef struct {
    bool returned;    /* matching descriptor returned by the SDK */
    bool successful;  /* on time, no transport fault; not optical feedback */
    size_t slot;
} hc_led_tx_result_t;

/* One nonblocking result check; no result before timeout is ESP_OK. The
 * output is initialized on valid owner calls, including errors. */
esp_err_t hc_led_transport_service(hc_led_tx_result_t *result);
bool hc_led_transport_has_outstanding(void);
/* Discard READY when permission is closed. Outstanding ownership is retained. */
void hc_led_transport_observe_permission(void);
/* Owner-only copy; no driver calls. */
typedef struct {
    bool ready, faulted;
    uint32_t driver_khz, max_transfer_bytes;
    uint8_t free_count, ready_count, outstanding_count, quarantine_count;
    uint64_t encode_errors, tx_errors, timeouts;
    int64_t deadline_us; /* 0 if no accepted in-flight transaction */
} hc_led_transport_info_t;
bool hc_led_transport_get_info(hc_led_transport_info_t *info);
/* Startup abort only; no transaction may own a buffer. */
esp_err_t hc_led_transport_abort(void);

#endif
