#include "enp_codec.h"

#include <string.h>

static bool width_valid(size_t width)
{
    return width == 1 || width == 2 || width == 4 || width == 8;
}

static uint64_t width_mask(size_t width)
{
    return width == 8 ? UINT64_MAX : (UINT64_C(1) << (width * 8)) - 1;
}

/* Internal fixed-offset access: every caller has already checked its span. */
static uint64_t get(const uint8_t *p, size_t width)
{
    uint64_t v = 0;
    for (size_t i = 0; i < width; ++i) {
        v |= (uint64_t)p[i] << (8 * i);
    }
    return v;
}

static void put(uint8_t *p, size_t width, uint64_t v)
{
    for (size_t i = 0; i < width; ++i) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

bool enp_read_uint(const uint8_t *data, size_t size, size_t offset,
                   size_t width, uint64_t *value)
{
    if (!data || !value || !width_valid(width) ||
        offset > size || width > size - offset) {
        return false;
    }
    *value = get(data + offset, width);
    return true;
}

bool enp_read_int(const uint8_t *data, size_t size, size_t offset,
                  size_t width, int64_t *value)
{
    uint64_t v;
    if (!value || !enp_read_uint(data, size, offset, width, &v)) {
        return false;
    }
    uint64_t mask = width_mask(width);
    *value = v > (mask >> 1) ? -1 - (int64_t)(mask - v) : (int64_t)v;
    return true;
}

bool enp_write_uint(uint8_t *data, size_t size, size_t offset,
                    size_t width, uint64_t value)
{
    if (!data || !width_valid(width) || offset > size ||
        width > size - offset || value > width_mask(width)) {
        return false;
    }
    put(data + offset, width, value);
    return true;
}

bool enp_write_int(uint8_t *data, size_t size, size_t offset,
                   size_t width, int64_t value)
{
    if (!width_valid(width)) {
        return false;
    }
    uint64_t mask = width_mask(width);
    int64_t max = (int64_t)(mask >> 1);
    if (value < -1 - max || value > max) {
        return false;
    }
    return enp_write_uint(data, size, offset, width, (uint64_t)value & mask);
}

static bool zero(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != 0) {
            return false;
        }
    }
    return true;
}

static bool group_valid(uint8_t group)
{
    return group >= 1 && group <= 11;
}

static bool catalogue_valid(uint8_t id)
{
    return id >= 1 && id <= 7;
}

static bool summary(const uint8_t *p, size_t n)
{
    if (n < 1 || p[0] > 7 || n != 1u + 13u * p[0]) {
        return false;
    }
    uint8_t previous = 0;
    for (size_t i = 1; i < n; i += 13) {
        uint8_t id = p[i];
        uint64_t count = get(p + i + 3, 2);
        uint64_t size = get(p + i + 5, 4);
        if (!catalogue_valid(id) || id <= previous || get(p + i + 1, 2) == 0 ||
            count > (id == 7 ? 384u : 256u) ||
            size > ENP_CATALOGUE_MAX || size < count * 2 ||
            (count == 0 && (size != 0 || get(p + i + 9, 4) != 0))) {
            return false;
        }
        previous = id;
    }
    return true;
}

static bool chunk(const uint8_t *p, size_t n, bool response)
{
    if (n < 13 || !catalogue_valid(p[0]) || get(p + 1, 2) == 0) {
        return false;
    }
    uint64_t offset = get(p + 7, 4);
    uint64_t length = get(p + 11, 2);
    return length > 0 && length <= ENP_CHUNK_MAX &&
           offset <= ENP_CATALOGUE_MAX && length <= ENP_CATALOGUE_MAX - offset &&
           n == 13u + (response ? length : 0u);
}

static bool quality(uint16_t q)
{
    return (q & ENP_QUALITY_RESERVED_MASK) == 0 &&
           (q & (ENP_QUALITY_FRESH | ENP_QUALITY_STALE)) !=
                (ENP_QUALITY_FRESH | ENP_QUALITY_STALE) &&
           (!(q & ENP_QUALITY_VALID) || (q & ENP_QUALITY_AVAILABLE));
}

bool enp_metric_value_valid(uint8_t type, const uint8_t *value, size_t length)
{
    static const uint8_t widths[] = {0, 1, 1, 1, 2, 2, 4, 4, 8, 8};
    if (type < ENP_VALUE_BOOL || type > ENP_VALUE_I64) {
        return false;
    }
    return length == 0 || (value && length == widths[type] &&
           (type != ENP_VALUE_BOOL || value[0] <= 1));
}

static bool metric_page(const uint8_t *p, size_t n)
{
    if (n < 23 || !group_valid(p[0]) || p[1] != 0) {
        return false;
    }
    uint64_t first = get(p + 2, 2);
    uint64_t next = get(p + 4, 2);
    uint8_t count = p[22];
    if (first == 0xffffu || first + count >= 0xffffu ||
        (next != 0xffffu && (count == 0 || next != first + count))) {
        return false;
    }
    size_t offset = 23;
    uint16_t previous = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (n - offset < 21) {
            return false;
        }
        const uint8_t *s = p + offset;
        uint16_t id = (uint16_t)get(s, 2);
        uint16_t q = (uint16_t)get(s + 2, 2);
        uint8_t length = s[4];
        if ((id >> 8) != p[0] || (i != 0 && id <= previous) ||
            !quality(q) || (length != 0 && !width_valid(length)) ||
            ((q & ENP_QUALITY_VALID) && length == 0) ||
            (!(q & ENP_QUALITY_AVAILABLE) && length != 0) ||
            (!(q & ENP_QUALITY_SEQUENCE_VALID) && !zero(s + 5, 8)) ||
            (!(q & ENP_QUALITY_TIMESTAMP_VALID) && !zero(s + 13, 8)) ||
            length > n - offset - 21) {
            return false;
        }
        previous = id;
        offset += 21u + length;
    }
    return offset == n;
}

static bool state_record(const uint8_t *p, size_t n)
{
    if (n != ENP_STATE_SIZE) {
        return false;
    }
    uint64_t valid = get(p + 20, 2);
    /* Control, Render and emergency authority are independent owner copies.
     * Historical confirmation still requires a valid confirmed-user record. */
    return (valid & ~UINT64_C(0x3f)) == 0 && p[22] <= 7 && p[23] <= 8 &&
           p[24] <= 2 && p[25] <= 2 && p[26] <= 1 &&
           ((valid & 1u) || (zero(p, 12) && zero(p + 22, 4) && zero(p + 27, 8))) &&
           ((valid & 2u) || zero(p + 47, 17)) &&
           ((valid & 4u) || zero(p + 12, 8)) &&
           ((valid & 8u) || (zero(p + 64, 33) && !(valid & 32u))) &&
           ((valid & 16u) || (p[26] == 0 && zero(p + 35, 12)));
}

static bool safety_record(const uint8_t *p, size_t n)
{
    if (n != ENP_SAFETY_SIZE) {
        return false;
    }
    uint64_t valid = get(p + 32, 2);
    /* Blockers/eligibility belong to the Safety snapshot, not the command-
     * bound Recovery record. Preserve unknown blocker bits for the consumer. */
    return (valid & ~UINT64_C(7)) == 0 && p[34] <= 1 && p[35] <= 6 &&
           p[44] <= 1 && p[45] <= 7 && p[46] <= 4 && p[47] <= 4 && p[48] <= 1 &&
           ((valid & 1u) || (zero(p, 8) && zero(p + 12, 20) &&
                            zero(p + 34, 6) && p[48] == 0)) &&
           ((valid & 2u) || (zero(p + 8, 4) && zero(p + 40, 5) && zero(p + 46, 2))) &&
           ((valid & 4u) || p[45] == 0) &&
           (p[44] == 0 || get(p + 40, 4) == 0);
}

static bool incident_record(const uint8_t *p, size_t n)
{
    if (n != ENP_INCIDENT_SIZE) {
        return false;
    }
    uint64_t valid = get(p + 12, 2);
    /* No retained incident means no dependent fields. For an existing
     * incident, measurement quality can describe an unavailable value. */
    if (!(valid & 1u)) {
        return zero(p, n);
    }
    uint64_t shutdown = get(p + 89, 2);
    return (valid & ~UINT64_C(0x1ff)) == 0 && p[14] <= 6 &&
           quality((uint16_t)get(p + 69, 2)) && quality((uint16_t)get(p + 71, 2)) &&
           (shutdown & ~UINT64_C(0x1f)) == 0 &&
           ((valid & 2u) || zero(p + 51, 8)) &&
           ((valid & 4u) || zero(p + 59, 8)) &&
           ((valid & 8u) || zero(p + 67, 2)) &&
           ((valid & 16u) || zero(p + 73, 8)) &&
           ((valid & 32u) || zero(p + 81, 8)) &&
           ((valid & 64u) || zero(p + 89, 58)) &&
           ((valid & 128u) || zero(p + 43, 8)) &&
           ((valid & 256u) || zero(p + 19, 24)) &&
           ((shutdown & 1u) || zero(p + 127, 8)) &&
           ((shutdown & 4u) || (zero(p + 111, 8) && zero(p + 135, 4))) &&
           ((shutdown & 8u) || (zero(p + 119, 8) && zero(p + 139, 4))) &&
           ((shutdown & 16u) || zero(p + 143, 4));
}

static bool subscription_values(uint16_t mask, uint64_t period, uint64_t lease)
{
    return (mask & 0xc000u) == 0 && (mask == 0 ?
           period == 0 && lease == 0 : period == 5000 && lease <= 30000);
}

static bool request(const uint8_t *p, size_t n)
{
    if (n < 23 || get(p + 16, 4) == 0 || get(p + 21, 2) != n - 23) {
        return false;
    }
    uint8_t type = p[20];
    p += 23;
    n -= 23;
    switch (type) {
    case ENP_GET_SUMMARY:
    case ENP_GET_STATE:
    case ENP_GET_SAFETY:
    case ENP_GET_INCIDENT:
    case ENP_GET_SUBSCRIPTIONS:
        return n == 0;
    case ENP_GET_CHUNK:
        return chunk(p, n, false);
    case ENP_GET_TELEMETRY:
    case ENP_GET_DIAGNOSTICS:
        return n == 3 && group_valid(p[0]);
    case ENP_GET_PERMIT:
        return n == 16 && get(p, 4) != 0;
    default:
        return false;
    }
}

static bool response(const uint8_t *p, size_t n)
{
    if (n < 24 || get(p + 16, 4) == 0 || p[20] < ENP_GET_SUMMARY ||
        p[20] > ENP_SUBSCRIPTION_RESULT || p[21] > ENP_RESPONSE_SAFETY_BLOCKED ||
        get(p + 22, 2) != n - 24) {
        return false;
    }
    uint8_t type = p[20];
    if (p[21] != ENP_RESPONSE_OK) {
        return n == 24;
    }
    p += 24;
    n -= 24;
    switch (type) {
    case ENP_GET_SUMMARY:
        return summary(p, n);
    case ENP_GET_CHUNK:
        return chunk(p, n, true);
    case ENP_GET_STATE:
        return state_record(p, n);
    case ENP_GET_TELEMETRY:
    case ENP_GET_DIAGNOSTICS:
        return metric_page(p, n);
    case ENP_GET_SAFETY:
        return safety_record(p, n);
    case ENP_GET_INCIDENT:
        return incident_record(p, n);
    case ENP_GET_SUBSCRIPTIONS:
    case ENP_SUBSCRIPTION_RESULT:
        return n == 10 && subscription_values((uint16_t)get(p, 2),
                                               get(p + 2, 4), get(p + 6, 4));
    case ENP_GET_PERMIT:
        return n == 44 && get(p, 4) != 0 && get(p + 24, 4) > 0 &&
               get(p + 24, 4) <= 5000 && !zero(p + 28, 16);
    default:
        return false;
    }
}

static enp_result_t command(const uint8_t *p, size_t n)
{
    if (n < 36 || get(p + 16, 4) == 0 || p[34] > ENP_INTENT_MANUAL_RECOVERY) {
        return ENP_INVALID_SCHEMA;
    }
    uint16_t op = (uint16_t)get(p + 20, 2);
    uint8_t intent = p[34], args = p[35];
    if ((intent == ENP_INTENT_MANUAL_RECOVERY && op != ENP_POWER_ON) ||
        n != 36u + args + (intent == ENP_INTENT_MANUAL_RECOVERY ? 16u : 0u) ||
        (intent == ENP_INTENT_MANUAL_RECOVERY && zero(p + 36 + args, 16))) {
        return ENP_INVALID_SCHEMA;
    }
    /* Explicit wire argument widths, not native command enum/struct layout. */
    static const uint8_t widths[] = {0, 0, 4, 0, 0, 2, 0, 0, 8, 8, 1, 4, 4, 1, 0};
    if (op < ENP_POWER_TOGGLE || op > ENP_OTA_START) {
        return ENP_UNSUPPORTED_OPERATION;
    }
    if (args != widths[op] || (op == ENP_SET_PRIMARY_PARAMETER_LIMIT && p[36] > 1)) {
        return ENP_INVALID_SCHEMA;
    }
    /* OTA is recognized syntactically; no backend. Toggle is local EC11 only. */
    return op == ENP_POWER_TOGGLE ? ENP_UNSUPPORTED_OPERATION : ENP_OK;
}

enp_result_t enp_codec_peek(const uint8_t *packet, size_t length,
                            enp_packet_view_t *view)
{
    if (!view) {
        return ENP_INVALID_ARGUMENT;
    }
    *view = (enp_packet_view_t){0};
    if (!packet) {
        return ENP_INVALID_ARGUMENT;
    }
    if (length < ENP_HEADER_SIZE + ENP_TAG_SIZE || length > ENP_STANDARD_MAX) {
        return ENP_INVALID_LENGTH;
    }
    if (get(packet, 2) != ENP_MAGIC) {
        return ENP_INVALID_MAGIC;
    }
    uint16_t payload = (uint16_t)get(packet + 6, 2);
    if (payload < ENP_TAG_SIZE || payload != length - ENP_HEADER_SIZE) {
        return ENP_INVALID_LENGTH;
    }
    view->header = (enp_header_t){
        .major = packet[2], .minor = packet[3], .type = packet[4], .flags = packet[5],
        .payload_length = payload, .source_id = get(packet + 8, 8),
        .destination_id = get(packet + 16, 8), .source_boot = get(packet + 24, 8),
        .destination_boot = get(packet + 32, 8), .sequence = (uint32_t)get(packet + 40, 4)
    };
    view->body = packet + ENP_HEADER_SIZE;
    view->body_length = payload - ENP_TAG_SIZE;
    return ENP_OK;
}

enp_result_t enp_codec_validate(const enp_packet_view_t *view)
{
    if (!view || !view->body) {
        return ENP_INVALID_ARGUMENT;
    }
    const enp_header_t *h = &view->header;
    const uint8_t *p = view->body;
    size_t n = view->body_length;
    if (n > ENP_BODY_MAX || h->payload_length != n + ENP_TAG_SIZE) {
        return ENP_INVALID_LENGTH;
    }
    if (!h->source_id || !h->destination_id || !h->source_boot) {
        return ENP_INVALID_IDENTITY;
    }
    if (h->major != ENP_MAJOR || h->minor != ENP_MINOR) {
        return ENP_UNSUPPORTED_VERSION;
    }
    if (h->flags != 0) {
        return ENP_INVALID_FLAGS;
    }
    if (h->type < ENP_HELLO || h->type > ENP_PROTOCOL_ERROR) {
        return ENP_UNSUPPORTED_TYPE;
    }
    if ((h->type == ENP_HELLO) != (h->sequence == 0)) {
        return ENP_INVALID_SEQUENCE;
    }
    if (h->type == ENP_HELLO) {
        if (n < 37 || p[0] < ENP_HELLO_INIT || p[0] > ENP_HELLO_READY || zero(p + 1, 16) ||
            ((p[0] == ENP_HELLO_INIT) != zero(p + 17, 16))) {
            return ENP_INVALID_SCHEMA;
        }
        if (p[0] != ENP_HELLO_INIT && !h->destination_boot) {
            return ENP_INVALID_IDENTITY;
        }
        uint64_t tx = get(p + 33, 2), rx = get(p + 35, 2);
        if (tx < ENP_HEADER_SIZE + ENP_TAG_SIZE || tx > ENP_EXTENDED_MAX ||
            rx < ENP_HEADER_SIZE + ENP_TAG_SIZE || rx > ENP_EXTENDED_MAX) {
            return ENP_INVALID_SCHEMA;
        }
        return (p[0] == ENP_HELLO_READY ? summary(p + 37, n - 37) : n == 37) ?
               ENP_OK : ENP_INVALID_SCHEMA;
    }
    if (!h->destination_boot) {
        return ENP_INVALID_IDENTITY;
    }
    if (n < ENP_TOKEN_SIZE || zero(p, ENP_TOKEN_SIZE)) {
        return ENP_INVALID_SCHEMA;
    }
    bool valid = false;
    switch (h->type) {
    case ENP_HEARTBEAT:
        valid = n == 29 && (p[16] == ENP_HEARTBEAT_PROBE || p[16] == ENP_HEARTBEAT_REPLY);
        break;
    case ENP_REQUEST:
        valid = request(p, n);
        break;
    case ENP_RESPONSE:
        valid = response(p, n);
        break;
    case ENP_COMMAND:
        return command(p, n);
    case ENP_COMMAND_ACK:
        valid = n == 23 && get(p + 16, 4) != 0 && p[22] <= ENP_RECEIPT_RATE_LIMITED;
        break;
    case ENP_STATE_UPDATE:
        valid = state_record(p + 16, n - 16);
        break;
    case ENP_TELEMETRY:
    case ENP_DIAGNOSTICS:
        valid = metric_page(p + 16, n - 16);
        break;
    case ENP_SAFETY_EVENT:
        valid = n >= 17 && ((p[16] == ENP_SAFETY_CURRENT && safety_record(p + 17, n - 17)) ||
                           (p[16] == ENP_SAFETY_INCIDENT && incident_record(p + 17, n - 17)));
        break;
    case ENP_SUBSCRIPTION:
        if (n == 31 && get(p + 16, 4) != 0 && p[20] >= ENP_SUBSCRIPTION_REPLACE && p[20] <= ENP_SUBSCRIPTION_CLEAR) {
            uint16_t mask = (uint16_t)get(p + 21, 2);
            uint64_t lease = get(p + 27, 4);
            valid = subscription_values(mask, get(p + 23, 4), lease) &&
                    (p[20] == ENP_SUBSCRIPTION_CLEAR ? mask == 0 : mask != 0 && lease != 0);
        }
        break;
    case ENP_PROTOCOL_ERROR:
        valid = n == 22 && p[21] >= ENP_ERROR_MALFORMED && p[21] <= ENP_ERROR_INVALID_FLAGS;
        break;
    default:
        break;
    }
    return valid ? ENP_OK : ENP_INVALID_SCHEMA;
}

enp_result_t enp_codec_prepare(const enp_header_t *header,
                               const uint8_t *body, size_t body_length,
                               uint8_t *packet, size_t capacity, size_t *written)
{
    if (!written) {
        return ENP_INVALID_ARGUMENT;
    }
    *written = 0;
    if (!header || !body || !packet) {
        return ENP_INVALID_ARGUMENT;
    }
    if (body_length > ENP_BODY_MAX ||
        capacity < ENP_HEADER_SIZE + body_length + ENP_TAG_SIZE) {
        return ENP_INVALID_LENGTH;
    }
    enp_packet_view_t view = {.header = *header, .body = body, .body_length = body_length};
    view.header.payload_length = (uint16_t)(body_length + ENP_TAG_SIZE);
    enp_result_t result = enp_codec_validate(&view);
    if (result != ENP_OK) {
        return result;
    }
    const enp_header_t *h = &view.header;
    memmove(packet + ENP_HEADER_SIZE, body, body_length);
    put(packet, 2, ENP_MAGIC);
    packet[2] = h->major;
    packet[3] = h->minor;
    packet[4] = h->type;
    packet[5] = h->flags;
    put(packet + 6, 2, h->payload_length);
    put(packet + 8, 8, h->source_id);
    put(packet + 16, 8, h->destination_id);
    put(packet + 24, 8, h->source_boot);
    put(packet + 32, 8, h->destination_boot);
    put(packet + 40, 4, h->sequence);
    memset(packet + ENP_HEADER_SIZE + body_length, 0, ENP_TAG_SIZE);
    *written = ENP_HEADER_SIZE + body_length + ENP_TAG_SIZE;
    return ENP_OK;
}
