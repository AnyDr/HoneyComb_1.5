#include "enp_auth.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return (unsigned)(c - '0');
    }
    assert(c >= 'a' && c <= 'f');
    return (unsigned)(c - 'a') + 10u;
}

static size_t from_hex(const char *text, uint8_t *out, size_t capacity)
{
    size_t n = strlen(text);
    assert(n % 2 == 0 && n / 2 <= capacity);
    for (size_t i = 0; i < n / 2; ++i) {
        out[i] = (uint8_t)(hex_digit(text[2 * i]) * 16u + hex_digit(text[2 * i + 1]));
    }
    return n / 2;
}

static void integer_tests(void)
{
    uint8_t b[10] = {0};
    for (size_t width = 1; width <= 8; width *= 2) {
        uint64_t max = width == 8 ? UINT64_MAX : (UINT64_C(1) << (8 * width)) - 1;
        int64_t hi = (int64_t)(max >> 1), lo = -1 - hi;
        uint64_t u;
        int64_t s;
        assert(enp_write_uint(b, sizeof(b), 1, width, max));
        assert(enp_read_uint(b, sizeof(b), 1, width, &u) && u == max);
        assert(enp_write_uint(b, sizeof(b), 1, width, 0));
        assert(enp_read_uint(b, sizeof(b), 1, width, &u) && u == 0);
        const int64_t values[] = {lo, -1, 0, hi};
        for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
            assert(enp_write_int(b, sizeof(b), 1, width, values[i]));
            assert(enp_read_int(b, sizeof(b), 1, width, &s) && s == values[i]);
        }
        if (width < 8) {
            assert(!enp_write_uint(b, sizeof(b), 1, width, max + 1));
            assert(!enp_write_int(b, sizeof(b), 1, width, hi + 1));
            assert(!enp_write_int(b, sizeof(b), 1, width, lo - 1));
        }
        assert(!enp_read_uint(b, sizeof(b), SIZE_MAX, width, &u));
        assert(!enp_read_int(b, 0, 0, width, &s));
        assert(!enp_write_uint(b, sizeof(b), sizeof(b), width, 0));
        assert(!enp_write_int(b, sizeof(b), SIZE_MAX, width, 0));
    }
    uint64_t u;
    assert(!enp_read_uint(b, sizeof(b), 0, 3, &u));
    assert(!enp_read_uint(NULL, sizeof(b), 0, 1, &u));
    assert(!enp_read_uint(b, sizeof(b), 0, 1, NULL));
    assert(enp_write_uint(b, sizeof(b), 0, 4, UINT32_C(0x89abcdef)));
    assert(b[0] == 0xef && b[1] == 0xcd && b[2] == 0xab && b[3] == 0x89);
    b[0] = 2;
    assert(!enp_metric_value_valid(ENP_VALUE_BOOL, b, 1));
    b[0] = 1;
    assert(enp_metric_value_valid(ENP_VALUE_BOOL, b, 1));
    assert(enp_metric_value_valid(ENP_VALUE_I64, NULL, 0));
    assert(enp_metric_value_valid(ENP_VALUE_I64, b, 8));
    assert(!enp_metric_value_valid(ENP_VALUE_I64, b, 4));
    assert(!enp_metric_value_valid(0, NULL, 0));
}

static void positive_tests(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE],
                           uint8_t *packet, size_t n, uint64_t src, uint64_t dst,
                           const enp_packet_view_t *view, const char *name)
{
    uint8_t out[ENP_STANDARD_MAX + 1];
    size_t written = SIZE_MAX;
    memset(out, 0xa5, sizeof(out));
    assert(enp_auth_encode(auth, key, &view->header, view->body, view->body_length,
                           out, n, &written) == ENP_OK);
    assert(written == n && memcmp(out, packet, n) == 0 && out[n] == 0xa5);
    assert(enp_auth_encode(auth, key, &view->header, out + ENP_HEADER_SIZE,
                           view->body_length, out, n, &written) == ENP_OK);
    assert(written == n && memcmp(out, packet, n) == 0);
    assert(enp_auth_encode(auth, key, &view->header, view->body, view->body_length,
                           out, n - 1, &written) == ENP_INVALID_LENGTH && written == 0);
    enp_packet_view_t decoded;
    for (size_t i = 0; i < n; ++i) {
        assert(enp_auth_decode(auth, key, src, dst, packet, i, &decoded) != ENP_OK);
        assert(decoded.body == NULL);
    }
    packet[n] = 0;
    assert(enp_auth_decode(auth, key, src, dst, packet, n + 1, &decoded) != ENP_OK);
    assert(decoded.body == NULL);
    /* Independently sign every shortened body: these reach the schema parser
     * rather than only testing the unauthenticated length/MAC rejection. */
    for (size_t i = 0; i < view->body_length; ++i) {
        const size_t partial = ENP_HEADER_SIZE + i;
        memcpy(out, packet, partial);
        assert(enp_write_uint(out, sizeof(out), 6, 2, i + ENP_TAG_SIZE));
        uint8_t digest[32];
        assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                               key, ENP_KEY_SIZE, out, partial, digest) == 0);
        memcpy(out + partial, digest, ENP_TAG_SIZE);
        assert(enp_auth_decode(auth, key, src, dst, out, partial + ENP_TAG_SIZE,
                               &decoded) != ENP_OK);
        assert(decoded.body == NULL);
    }
    /* Every one-bit corruption, including header, body and tag. */
    for (size_t i = 0; i < n; ++i) {
        for (unsigned bit = 0; bit < 8; ++bit) {
            packet[i] ^= (uint8_t)(1u << bit);
            assert(enp_auth_decode(auth, key, src, dst, packet, n, &decoded) != ENP_OK);
            assert(decoded.body == NULL);
            packet[i] ^= (uint8_t)(1u << bit);
        }
    }
    uint8_t wrong_key[ENP_KEY_SIZE];
    memcpy(wrong_key, key, sizeof(wrong_key));
    wrong_key[0] ^= 1;
    assert(enp_auth_decode(auth, wrong_key, src, dst, packet, n, &decoded) == ENP_AUTH_FAILED);
    assert(enp_auth_decode(auth, key, src, dst, packet, n, &decoded) == ENP_OK);
    if (strcmp(name, "telemetry_negative_current") == 0) {
        int64_t value;
        assert(enp_read_int(decoded.body, decoded.body_length, 60, 8, &value));
        assert(value == -12345);
    }
    if (strcmp(name, "telemetry_temperature") == 0) {
        int64_t value;
        assert(enp_read_int(decoded.body, decoded.body_length, 60, 2, &value));
        assert(value == 353);
    }
    if (strcmp(name, "set_brightness") == 0) {
        /* Construct this command independently with checked scalar writes. */
        uint8_t body[37] = {0};
        for (size_t i = 0; i < ENP_TOKEN_SIZE; ++i) {
            body[i] = (uint8_t)(17 + i);
        }
        assert(enp_write_uint(body, sizeof(body), 16, 4, 42));
        assert(enp_write_uint(body, sizeof(body), 20, 2, ENP_SET_BRIGHTNESS));
        assert(enp_write_uint(body, sizeof(body), 22, 8, 7));
        assert(enp_write_uint(body, sizeof(body), 30, 4, 2));
        body[35] = 1;
        body[36] = 38;
        const enp_header_t header = {
            .major = ENP_MAJOR, .minor = ENP_MINOR, .type = ENP_COMMAND,
            .source_id = 1, .destination_id = 2, .source_boot = 17,
            .destination_boot = 34, .sequence = 3
        };
        assert(enp_auth_encode(auth, key, &header, body, sizeof(body),
                               out, sizeof(out), &written) == ENP_OK);
        assert(written == n && memcmp(out, packet, n) == 0);
    }
}

/* Exercise identical record validation on pushes and GET responses. Each
 * invalid TX case is also checked as an RX fixture with a reference MAC. */
static void record_case(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE],
                        uint8_t request_type, const uint8_t *record, size_t size,
                        bool valid)
{
    uint8_t body[ENP_BODY_MAX] = {0}, packet[ENP_STANDARD_MAX];
    for (unsigned response = 0; response < 2; ++response) {
        memset(body, 0, sizeof(body));
        memset(body, 1, ENP_TOKEN_SIZE);
        size_t offset;
        enp_header_t header = {
            .major = ENP_MAJOR, .minor = ENP_MINOR,
            .source_id = 1, .destination_id = 2, .source_boot = 17,
            .destination_boot = 34, .sequence = 1
        };
        if (response) {
            header.type = ENP_RESPONSE;
            body[16] = 1;
            body[20] = request_type;
            assert(enp_write_uint(body, sizeof(body), 22, 2, size));
            offset = 24;
        } else if (request_type == ENP_GET_STATE) {
            header.type = ENP_STATE_UPDATE;
            offset = 16;
        } else {
            header.type = ENP_SAFETY_EVENT;
            body[16] = request_type == ENP_GET_SAFETY ? ENP_SAFETY_CURRENT : ENP_SAFETY_INCIDENT;
            offset = 17;
        }
        memset(body + offset, 0, size);
        size_t written;
        assert(enp_auth_encode(auth, key, &header, body, offset + size,
                               packet, sizeof(packet), &written) == ENP_OK);
        size_t length = written;
        memcpy(body + offset, record, size);
        enp_result_t expected = valid ? ENP_OK : ENP_INVALID_SCHEMA;
        uint8_t original[ENP_STANDARD_MAX];
        memcpy(original, packet, length);
        assert(enp_auth_encode(auth, key, &header, body, offset + size,
                               packet, sizeof(packet), &written) == expected);
        assert(written == (valid ? length : 0));
        if (!valid) {
            memcpy(packet, original, length);
            memcpy(packet + ENP_HEADER_SIZE + offset, record, size);
            uint8_t digest[32];
            assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                                   key, ENP_KEY_SIZE, packet, length - ENP_TAG_SIZE,
                                   digest) == 0);
            memcpy(packet + length - ENP_TAG_SIZE, digest, ENP_TAG_SIZE);
        }
        enp_packet_view_t view;
        assert(enp_auth_decode(auth, key, 1, 2, packet, length, &view) == expected);
        if (valid) {
            assert(view.body_length == offset + size &&
                   memcmp(view.body + offset, record, size) == 0);
        } else {
            assert(view.body == NULL);
        }
    }
}

static void validity_tests(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE])
{
    /* Canonical zero, independent State groups and historical confirmation. */
    static const struct { uint8_t offset, size, bit; } state[] = {
        {0, 12, 0}, {22, 4, 0}, {27, 8, 0}, {47, 17, 1},
        {12, 8, 2}, {64, 33, 3}, {26, 1, 4}, {35, 12, 4}
    };
    uint8_t record[ENP_INCIDENT_SIZE] = {0};
    for (unsigned mask = 0; mask < 64; ++mask) {
        memset(record, 0, sizeof(record));
        record[20] = (uint8_t)mask;
        for (size_t i = 0; i < sizeof(state) / sizeof(state[0]); ++i) {
            if (mask & (1u << state[i].bit)) {
                memset(record + state[i].offset, 1, state[i].size);
            }
        }
        bool valid = !(mask & 32u) || (mask & 8u);
        record_case(auth, key, ENP_GET_STATE, record, ENP_STATE_SIZE, valid);
    }
    memset(record, 0, sizeof(record));
    for (size_t i = 0; i < sizeof(state) / sizeof(state[0]); ++i) {
        for (size_t j = 0; j < state[i].size; ++j) {
            record[state[i].offset + j] = 1;
            record_case(auth, key, ENP_GET_STATE, record, ENP_STATE_SIZE, false);
            record[state[i].offset + j] = 0;
        }
    }
    record[20] = 0x40;
    record_case(auth, key, ENP_GET_STATE, record, ENP_STATE_SIZE, false);
    memset(record, 0, sizeof(record));
    record[22] = 4; record[24] = 2; record[26] = 1;
    record_case(auth, key, ENP_GET_STATE, record, ENP_STATE_SIZE, false);

    /* Authority may be published without a coherent Safety or Recovery copy. */
    static const struct { uint8_t offset, size, bit; } safety[] = {
        {0, 8, 0}, {12, 20, 0}, {34, 6, 0}, {48, 1, 0},
        {8, 4, 1}, {40, 4, 1}, {44, 1, 1}, {46, 2, 1}, {45, 1, 2}
    };
    for (unsigned mask = 0; mask < 8; ++mask) {
        memset(record, 0, sizeof(record));
        record[32] = (uint8_t)mask;
        for (size_t i = 0; i < sizeof(safety) / sizeof(safety[0]); ++i) {
            if ((mask & (1u << safety[i].bit)) && safety[i].offset != 44) {
                memset(record + safety[i].offset, 1, safety[i].size);
            }
        }
        record_case(auth, key, ENP_GET_SAFETY, record, ENP_SAFETY_SIZE, true);
    }
    memset(record, 0, sizeof(record));
    for (size_t i = 0; i < sizeof(safety) / sizeof(safety[0]); ++i) {
        for (size_t j = 0; j < safety[i].size; ++j) {
            record[safety[i].offset + j] = 1;
            record_case(auth, key, ENP_GET_SAFETY, record, ENP_SAFETY_SIZE, false);
            record[safety[i].offset + j] = 0;
        }
    }
    record[34] = 1; record[44] = 1; record[48] = 1;
    record_case(auth, key, ENP_GET_SAFETY, record, ENP_SAFETY_SIZE, false);
    memset(record, 0, sizeof(record));
    record[32] = 2; record[44] = 1;
    record_case(auth, key, ENP_GET_SAFETY, record, ENP_SAFETY_SIZE, true);
    record[43] = 0x80; /* Unknown blocker is retained, never eligible. */
    record_case(auth, key, ENP_GET_SAFETY, record, ENP_SAFETY_SIZE, false);
    record[44] = 0;
    record_case(auth, key, ENP_GET_SAFETY, record, ENP_SAFETY_SIZE, true);
    record[32] = 8;
    record_case(auth, key, ENP_GET_SAFETY, record, ENP_SAFETY_SIZE, false);

    /* Missing retained incident is entirely zero; valid incident may retain
     * error quality independently of its unavailable numerical measurement. */
    memset(record, 0, sizeof(record));
    record_case(auth, key, ENP_GET_INCIDENT, record, ENP_INCIDENT_SIZE, true);
    for (size_t i = 0; i < ENP_INCIDENT_SIZE; ++i) {
        if (i == 12) continue; /* Record validity itself. */
        record[i] = 1;
        record_case(auth, key, ENP_GET_INCIDENT, record, ENP_INCIDENT_SIZE, false);
        record[i] = 0;
    }
    for (unsigned bit = 1; bit < 9; ++bit) {
        assert(enp_write_uint(record, sizeof(record), 12, 2, 1u << bit));
        record_case(auth, key, ENP_GET_INCIDENT, record, ENP_INCIDENT_SIZE, false);
    }
    static const struct { uint8_t offset, size, bit; } incident[] = {
        {51, 8, 1}, {59, 8, 2}, {67, 2, 3}, {73, 8, 4},
        {81, 8, 5}, {89, 58, 6}, {43, 8, 7}, {19, 24, 8}
    };
    for (unsigned mask = 1; mask < 512; mask += 2) {
        memset(record, 0, sizeof(record));
        assert(enp_write_uint(record, sizeof(record), 12, 2, mask));
        for (size_t i = 0; i < sizeof(incident) / sizeof(incident[0]); ++i) {
            if (mask & (1u << incident[i].bit)) {
                memset(record + incident[i].offset, 1, incident[i].size);
            }
        }
        if (mask & 64u) {
            record[89] = 0x1f;
            record[90] = 0;
        }
        record_case(auth, key, ENP_GET_INCIDENT, record, ENP_INCIDENT_SIZE, true);
    }
    memset(record, 0, sizeof(record));
    record[12] = 1;
    for (size_t i = 0; i < sizeof(incident) / sizeof(incident[0]); ++i) {
        for (size_t j = 0; j < incident[i].size; ++j) {
            record[incident[i].offset + j] = 1;
            record_case(auth, key, ENP_GET_INCIDENT, record, ENP_INCIDENT_SIZE, false);
            record[incident[i].offset + j] = 0;
        }
    }
    record[70] = 2; /* Current ERROR quality, unavailable numeric value. */
    record_case(auth, key, ENP_GET_INCIDENT, record, ENP_INCIDENT_SIZE, true);
    record[59] = 1;
    record_case(auth, key, ENP_GET_INCIDENT, record, ENP_INCIDENT_SIZE, false);
    record[59] = 0;
    record[12] = 65; /* Retained incident + shutdown record. */
    record[127] = 1;
    record_case(auth, key, ENP_GET_INCIDENT, record, ENP_INCIDENT_SIZE, false);
    record[89] = 1; /* Completion timestamp becomes valid. */
    record_case(auth, key, ENP_GET_INCIDENT, record, ENP_INCIDENT_SIZE, true);
}

int main(int argc, char **argv)
{
    integer_tests();
    assert(argc == 7);
    uint8_t key[ENP_KEY_SIZE], packet[ENP_STANDARD_MAX + 1];
    assert(from_hex(argv[1], key, sizeof(key)) == sizeof(key));
    size_t n = from_hex(argv[2], packet, sizeof(packet));
    enp_result_t expected = (enp_result_t)strtoul(argv[3], NULL, 10);
    uint64_t src = strtoull(argv[4], NULL, 10), dst = strtoull(argv[5], NULL, 10);
    enp_auth_t auth = {0};
    enp_packet_view_t view;
    assert(enp_auth_init(&auth) == ENP_OK);
    if (strcmp(argv[6], "hello_1") == 0) {
        validity_tests(&auth, key);
    }
    enp_result_t result = enp_auth_decode(&auth, key, src, dst, packet, n, &view);
    if (result != expected) {
        fprintf(stderr, "%s: expected %d, received %d\n", argv[6], (int)expected, (int)result);
        abort();
    }
    if (result == ENP_OK && strcmp(argv[6], "wrong_session_token") != 0) {
        positive_tests(&auth, key, packet, n, src, dst, &view, argv[6]);
    } else if (result != ENP_OK) {
        assert(view.body == NULL);
    }
    enp_auth_deinit(&auth);
    assert(!auth.ready);
    return 0;
}
