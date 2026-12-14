#include "enp_auth.h"

#include <string.h>
#include "mbedtls/constant_time.h"
#include "mbedtls/platform_util.h"

enp_result_t enp_auth_init(enp_auth_t *auth)
{
    if (!auth) {
        return ENP_INVALID_ARGUMENT;
    }
    auth->ready = false;
    mbedtls_md_init(&auth->md);
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!info || mbedtls_md_setup(&auth->md, info, 1) != 0) {
        mbedtls_md_free(&auth->md);
        return ENP_CRYPTO_ERROR;
    }
    auth->ready = true;
    return ENP_OK;
}

void enp_auth_deinit(enp_auth_t *auth)
{
    if (auth && auth->ready) {
        mbedtls_md_free(&auth->md);
        auth->ready = false;
    }
}

static enp_result_t digest(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE],
                           const uint8_t *data, size_t length, uint8_t out[32])
{
    if (!auth || !key || !data) {
        return ENP_INVALID_ARGUMENT;
    }
    if (!auth->ready) {
        return ENP_CRYPTO_ERROR;
    }
    if (mbedtls_md_hmac_starts(&auth->md, key, ENP_KEY_SIZE) != 0 ||
        mbedtls_md_hmac_update(&auth->md, data, length) != 0 ||
        mbedtls_md_hmac_finish(&auth->md, out) != 0) {
        return ENP_CRYPTO_ERROR;
    }
    return ENP_OK;
}

enp_result_t enp_auth_verify(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE],
                             const uint8_t *packet, size_t length)
{
    if (!packet) {
        return ENP_INVALID_ARGUMENT;
    }
    if (length < ENP_HEADER_SIZE + ENP_TAG_SIZE || length > ENP_STANDARD_MAX) {
        return ENP_INVALID_LENGTH;
    }
    uint8_t mac[32];
    enp_result_t result = digest(auth, key, packet, length - ENP_TAG_SIZE, mac);
    if (result == ENP_OK &&
        mbedtls_ct_memcmp(mac, packet + length - ENP_TAG_SIZE, ENP_TAG_SIZE) != 0) {
        result = ENP_AUTH_FAILED;
    }
    mbedtls_platform_zeroize(mac, sizeof(mac));
    return result;
}

enp_result_t enp_auth_decode(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE],
                             uint64_t expected_source, uint64_t expected_destination,
                             const uint8_t *packet, size_t length, enp_packet_view_t *view)
{
    if (!view) {
        return ENP_INVALID_ARGUMENT;
    }
    *view = (enp_packet_view_t){0};
    enp_packet_view_t candidate;
    enp_result_t result = enp_codec_peek(packet, length, &candidate);
    if (result != ENP_OK) {
        return result;
    }
    if (!expected_source || !expected_destination ||
        candidate.header.source_id != expected_source ||
        candidate.header.destination_id != expected_destination) {
        return ENP_INVALID_IDENTITY;
    }
    result = enp_auth_verify(auth, key, packet, length);
    if (result == ENP_OK) {
        result = enp_codec_validate(&candidate);
    }
    if (result == ENP_OK) {
        *view = candidate;
    }
    return result;
}

enp_result_t enp_auth_encode(enp_auth_t *auth, const uint8_t key[ENP_KEY_SIZE],
                             const enp_header_t *header,
                             const uint8_t *body, size_t body_length,
                             uint8_t *packet, size_t capacity, size_t *written)
{
    if (!written) {
        return ENP_INVALID_ARGUMENT;
    }
    *written = 0;
    size_t length = 0;
    enp_result_t result = enp_codec_prepare(header, body, body_length,
                                            packet, capacity, &length);
    if (result != ENP_OK) {
        return result;
    }
    uint8_t mac[32];
    result = digest(auth, key, packet, length - ENP_TAG_SIZE, mac);
    if (result == ENP_OK) {
        memcpy(packet + length - ENP_TAG_SIZE, mac, ENP_TAG_SIZE);
        *written = length;
    }
    mbedtls_platform_zeroize(mac, sizeof(mac));
    return result;
}
