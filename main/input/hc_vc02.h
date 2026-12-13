#ifndef HC_VC02_H
#define HC_VC02_H
#include "esp_err.h"
#include "hc_types.h"

typedef struct {
    bool available, frame_seen, last_command_valid;
    uint32_t valid_frames, invalid_frames, unknown_frames, uart_errors, flushes;
    uint32_t accepted, rejected, last_identifier;
    uint8_t last_id;
    int64_t last_frame_us;
    int32_t last_error;
    hc_command_result_t last_admission;
} hc_vc02_metrics_t;

/* Exclusive HC_Input UART1 owner. No TX and no recognition sound control. */
esp_err_t hc_vc02_init(void);
void hc_vc02_service(int64_t now_us, uint32_t generation, uint64_t epoch);
void hc_vc02_get_metrics(hc_vc02_metrics_t *copy);
#endif
