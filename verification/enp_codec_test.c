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
