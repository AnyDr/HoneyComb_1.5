#ifndef HC_ENP_CATALOGUE_H
#define HC_ENP_CATALOGUE_H

#include "enp_protocol.h"

enum { HC_CATALOGUE_COUNT = 7, HC_CATALOGUE_SUMMARY_SIZE = 92,
       HC_CATALOGUE_RECORD_MAX = 320 };

/* Owner supplies immutable provisioned identity and real build metadata.
 * Optional unknown text is empty, never fabricated. No credentials. */
typedef struct {
    uint64_t device_id;
    uint16_t device_type;
    uint8_t mac[6];
    const char *name, *hardware_revision, *firmware_version, *mcu, *build_id;
} hc_catalogue_identity_t;

typedef struct {
    bool ready;
    uint16_t device_length;
    uint8_t device_record[HC_CATALOGUE_RECORD_MAX];
    uint8_t summary[HC_CATALOGUE_SUMMARY_SIZE];
} hc_catalogue_t;

/* Called by Communication owner before publishing READY. Registry is immutable.
 * Failure leaves ready false. No heap, callbacks or hardware access. */
bool hc_catalogue_init(hc_catalogue_t *catalogue, const hc_catalogue_identity_t *identity);
bool hc_catalogue_summary(const hc_catalogue_t *catalogue, bool read_authorized,
                          uint8_t *out, size_t capacity, size_t *written);
/* Caller validates permission and exact summary version/CRC before invoking.
 * Whole requested range must fit; never truncate or return stale bytes. */
bool hc_catalogue_chunk(const hc_catalogue_t *catalogue, uint8_t id,
                        uint32_t offset, uint16_t length,
                        uint8_t *out, size_t capacity);

#endif
