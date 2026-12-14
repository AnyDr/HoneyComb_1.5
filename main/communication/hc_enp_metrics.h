#ifndef HC_ENP_METRICS_H
#define HC_ENP_METRICS_H

#include "enp_protocol.h"

enum { HC_METRIC_PAGE_HEADER = 23, HC_METRIC_SAMPLE_HEADER = 21,
       HC_METRIC_RESPONSE_MAX = ENP_BODY_MAX - 24, HC_TELEMETRY_METRIC_COUNT = 18 };

typedef struct {
    uint64_t value, sequence, timestamp_us;
    uint16_t quality;
    uint8_t width;
} hc_enp_metric_sample_t;

typedef struct {
    uint8_t *out;
    size_t capacity, used;
    uint16_t first;
    uint8_t count, group;
} hc_enp_metric_page_t;

/* A single bounded page, not a cache. Signed values use their exact-width
 * two's-complement representation. Absent values have width zero. */
bool hc_enp_metric_page_begin(hc_enp_metric_page_t *page, uint8_t *out, size_t capacity,
    uint8_t group, uint16_t cursor, uint64_t captured_us, uint64_t serialized_us);
bool hc_enp_metric_page_append(hc_enp_metric_page_t *page, uint16_t id,
    const hc_enp_metric_sample_t *sample);
bool hc_enp_metric_page_finish(hc_enp_metric_page_t *page, uint16_t total, size_t *written);

/* Communication owner only. Zero-wait snapshot, group 7, stable cursor.
 * No acquisition, energy integration, sensor configuration or Safety writes. */
enp_response_status_t hc_enp_telemetry_read(uint8_t group, uint16_t cursor,
    uint64_t now_us, uint8_t *out, size_t capacity, size_t *written);

#endif
