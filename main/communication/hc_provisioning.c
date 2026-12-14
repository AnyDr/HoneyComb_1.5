#include "hc_provisioning.h"

#include <string.h>
#include "esp_mac.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "mbedtls/platform_util.h"

static bool nonzero(const uint8_t *p, size_t n)
{
    uint8_t bits = 0;
    for (size_t i = 0; i < n; ++i) bits |= p[i];
    return bits != 0;
}

static bool unicast(const uint8_t *mac)
{
    return mac && !(mac[0] & 1U) && nonzero(mac, 6);
}

static uint64_t read_le(const uint8_t *p, size_t n)
{
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) v |= (uint64_t)p[i] << (8U * i);
    return v;
}

static bool valid_name(const uint8_t *p, size_t n)
{
    /* UTF-8, excluding embedded NUL, overlong encodings and surrogates. */
    for (size_t i = 0; i < n;) {
        const uint8_t c = p[i++];
        if (c == 0) return false;
        if (c < 0x80) continue;
        unsigned tail;
        uint8_t low = 0x80, high = 0xbf;
        if (c >= 0xc2 && c <= 0xdf) tail = 1;
        else if (c >= 0xe0 && c <= 0xef) {
            tail = 2;
            if (c == 0xe0) low = 0xa0;
            if (c == 0xed) high = 0x9f;
        } else if (c >= 0xf0 && c <= 0xf4) {
            tail = 3;
            if (c == 0xf0) low = 0x90;
            if (c == 0xf4) high = 0x8f;
        } else return false;
        if (tail > n - i || p[i] < low || p[i] > high) return false;
        ++i;
        for (unsigned j = 1; j < tail; ++j, ++i)
            if (p[i] < 0x80 || p[i] > 0xbf) return false;
    }
    return true;
}

static bool role_valid(uint8_t role)
{
    return role == HC_ROLE_EXECUTOR || role == HC_ROLE_CONTROLLER;
}

void hc_provisioning_clear(hc_provisioning_t *out)
{
    if (out) mbedtls_platform_zeroize(out, sizeof(*out));
}

void hc_provisioning_clear_radio_keys(hc_provisioning_t *out)
{
    if (!out) return;
    mbedtls_platform_zeroize(out->pmk, sizeof(out->pmk));
    for (unsigned i = 0; i < HC_PROVISION_MAX_PEERS; ++i)
        mbedtls_platform_zeroize(out->physical[i].lmk, sizeof(out->physical[i].lmk));
}

bool hc_provisioning_decode(const uint8_t *data, size_t length,
                            const uint8_t expected_mac[HC_ESPNOW_MAC_SIZE],
                            hc_provisioning_t *out)
{
    if (!out) return false;
    hc_provisioning_clear(out);
    if (!data || !unicast(expected_mac) || length < 41 || length > HC_PROVISION_MAX_SIZE ||
        memcmp(data, "ENPV", 4) != 0 || data[4] != 1) return false;
    const unsigned pn = data[5], ln = data[6], name = data[40];
    if (!pn || pn > HC_PROVISION_MAX_PEERS || !ln || ln > HC_PROVISION_MAX_PEERS ||
        !name || name > HC_PROVISION_MAX_NAME ||
        length != 41U + name + 22U * pn + 43U * ln ||
        !role_valid(data[7]) || !read_le(data + 8, 8) ||
        memcmp(data + 16, expected_mac, 6) || !nonzero(data + 22, 16) ||
        !read_le(data + 38, 2) || !valid_name(data + 41, name)) return false;
    out->physical_count = (uint8_t)pn;
    out->logical_count = (uint8_t)ln;
    out->role = data[7];
    out->device_id = read_le(data + 8, 8);
    out->device_type = (uint16_t)read_le(data + 38, 2);
    memcpy(out->mac, data + 16, 6);
    memcpy(out->pmk, data + 22, 16);
    memcpy(out->name, data + 41, name);
    const uint8_t *p = data + 41 + name;
    for (unsigned i = 0; i < pn; ++i, p += 22) {
        if (!unicast(p) || !memcmp(p, out->mac, 6) || !nonzero(p + 6, 16) ||
            !memcmp(p + 6, out->pmk, 16)) goto invalid;
        for (unsigned j = 0; j < i; ++j)
            if (!memcmp(p, out->physical[j].mac, 6) ||
                !memcmp(p + 6, out->physical[j].lmk, 16)) goto invalid;
        memcpy(out->physical[i].mac, p, 6);
        memcpy(out->physical[i].lmk, p + 6, 16);
    }
    unsigned bound = 0, controllers = out->role == HC_ROLE_CONTROLLER;
    for (unsigned i = 0; i < ln; ++i, p += 43) {
        hc_logical_peer_t *peer = &out->logical[i];
        peer->id = read_le(p, 8);
        peer->physical_index = p[8];
        peer->role = p[9];
        peer->permissions = p[10];
        if (!peer->id || peer->id == out->device_id || peer->physical_index >= pn ||
            !role_valid(peer->role) || (peer->permissions & 0xf0U) ||
            (peer->role == HC_ROLE_EXECUTOR && (peer->permissions & 6U)) ||
            ((peer->permissions & HC_PERMISSION_MANUAL_RECOVERY) &&
             !(peer->permissions & HC_PERMISSION_CONTROL)) ||
            !nonzero(p + 11, ENP_KEY_SIZE)) goto invalid;
        if (peer->role == HC_ROLE_CONTROLLER && ++controllers > 2U) goto invalid;
        for (unsigned j = 0; j < i; ++j)
            if (peer->id == out->logical[j].id ||
                !memcmp(p + 11, out->logical[j].key, ENP_KEY_SIZE)) goto invalid;
        memcpy(peer->key, p + 11, ENP_KEY_SIZE);
        bound |= 1U << peer->physical_index;
    }
    if (bound != (1U << pn) - 1U) goto invalid;
    return true;
invalid:
    hc_provisioning_clear(out);
    return false;
}

esp_err_t hc_provisioning_read_mac(uint8_t mac[HC_ESPNOW_MAC_SIZE])
{
    if (!mac) return ESP_ERR_INVALID_ARG;
    return esp_read_mac(mac, ESP_MAC_WIFI_STA);
}

esp_err_t hc_provisioning_load(hc_provisioning_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    hc_provisioning_clear(out);
    uint8_t mac[6];
    esp_err_t err = hc_provisioning_read_mac(mac);
    if (err != ESP_OK) return err == ESP_ERR_NOT_FOUND ? ESP_FAIL : err;
    err = nvs_flash_init();
    if (err != ESP_OK) return err == ESP_ERR_NOT_FOUND ? ESP_FAIL : err;
    nvs_handle_t handle;
    err = nvs_open("enp", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) return err == ESP_ERR_NOT_FOUND ? ESP_FAIL : err;
    uint8_t data[HC_PROVISION_MAX_SIZE];
    size_t size = sizeof(data);
    err = nvs_get_blob(handle, "config", data, &size);
    nvs_close(handle);
    if (err == ESP_OK && !hc_provisioning_decode(data, size, mac, out))
        err = ESP_ERR_INVALID_ARG;
    mbedtls_platform_zeroize(data, sizeof(data));
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NOT_FOUND;
    return err == ESP_ERR_NOT_FOUND ? ESP_FAIL : err;
}
