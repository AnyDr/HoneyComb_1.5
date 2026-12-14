#ifndef ENP_CODEC_H
#define ENP_CODEC_H

#include "enp_protocol.h"

/* Checked little-endian fields. Width is 1, 2, 4 or 8 bytes.
 * Signed helpers implement two's complement without out-of-range signed casts. */
bool enp_read_uint(const uint8_t *data, size_t size, size_t offset,
                   size_t width, uint64_t *value);
bool enp_read_int(const uint8_t *data, size_t size, size_t offset,
                  size_t width, int64_t *value);
bool enp_write_uint(uint8_t *data, size_t size, size_t offset,
                    size_t width, uint64_t value);
bool enp_write_int(uint8_t *data, size_t size, size_t offset,
                   size_t width, int64_t value);

/* Untrusted envelope inspection ONLY, for provisioned key selection.
 * Never dispatch from this view before authentication and validation. */
enp_result_t enp_codec_peek(const uint8_t *packet, size_t length,
                            enp_packet_view_t *view);
/* Stateless schema checks; caller must authenticate first on RX.
 * Session/token match, permissions, replay, descriptor-dependent ranges,
 * metric descriptor lookup and catalogue stream validation are higher layers. */
enp_result_t enp_codec_validate(const enp_packet_view_t *view);

/* Check a metric against its independently validated catalogue descriptor.
 * A zero-length absent value is allowed; page quality checks are separate. */
bool enp_metric_value_valid(uint8_t type, const uint8_t *value, size_t length);

/* Prepare header/body in caller storage, leaving tag for enp_auth_encode.
 * Header payload_length is derived, never trusted. Body may overlap packet.
 * On failure written is zero; an unsigned packet must never be transmitted. */
enp_result_t enp_codec_prepare(const enp_header_t *header,
                               const uint8_t *body, size_t body_length,
                               uint8_t *packet, size_t capacity, size_t *written);

#endif
