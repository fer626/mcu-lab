#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "mbedtls/gcm.h"
#include "ota_crypto.h"

static const char *TAG = "ota_crypto";

esp_err_t ota_frame_seal(const uint8_t key[16], uint8_t src, uint32_t seq,
                         ota_hdr_t *hdr, const uint8_t *plain, size_t len,
                         uint8_t *out, size_t *out_len)
{
    if (key == NULL || hdr == NULL || out == NULL || out_len == NULL ||
        len > OTA_CHUNK_PAYLOAD || (len > 0 && plain == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }

    hdr->magic = OTA_MAGIC;
    hdr->proto_ver = OTA_PROTOCOL_VERSION;
    hdr->flags = 1;
    hdr->seq = seq;
    hdr->len = (uint16_t)len;
    hdr->reserved = 0;
    uint32_t crc = 0;
    ota_crc32(plain, len, &crc);
    hdr->crc32 = crc;

    ota_hdr_encode(hdr, out);
    uint8_t *nonce = out + OTA_HDR_LEN;
    uint8_t *ct = out + OTA_HDR_LEN + OTA_CRYPTO_NONCE_LEN;
    uint8_t *tag = ct + len;

    nonce[0] = src;
    memcpy(nonce + 1, &seq, sizeof(seq));
    esp_fill_random(nonce + 5, OTA_CRYPTO_NONCE_LEN - 5);

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 128);
    size_t produced = 0, tail = 0;
    uint8_t tail_buf[OTA_CRYPTO_TAG_LEN];

    if (ret == 0) {
        ret = mbedtls_gcm_starts(&gcm, MBEDTLS_GCM_ENCRYPT, nonce, OTA_CRYPTO_NONCE_LEN);
    }
    if (ret == 0) {
        ret = mbedtls_gcm_update_ad(&gcm, out, OTA_HDR_LEN);
    }
    if (ret == 0 && len > 0) {
        ret = mbedtls_gcm_update(&gcm, plain, len, ct, len, &produced);
    }
    if (ret == 0) {
        ret = mbedtls_gcm_finish(&gcm, tail_buf, sizeof(tail_buf), &tail,
                                 tag, OTA_CRYPTO_TAG_LEN);
    }
    mbedtls_gcm_free(&gcm);

    if (ret != 0) {
        ESP_LOGE(TAG, "gcm seal failed: -0x%04X", -ret);
        return ESP_FAIL;
    }
    *out_len = ota_frame_size((uint16_t)len);
    return ESP_OK;
}

esp_err_t ota_frame_open(const uint8_t key[16], const uint8_t *in, size_t in_len,
                         ota_hdr_t *hdr, uint8_t *plain, size_t *plain_len)
{
    if (key == NULL || in == NULL || hdr == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ota_hdr_decode(in, hdr) != 0 || hdr->flags != 1) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t want = ota_frame_size(hdr->len);
    if (in_len != want || (hdr->len > 0 && plain == NULL)) {
        return ESP_ERR_INVALID_SIZE;
    }

    const uint8_t *nonce = in + OTA_HDR_LEN;
    const uint8_t *ct = nonce + OTA_CRYPTO_NONCE_LEN;
    const uint8_t *tag = ct + hdr->len;
    uint8_t scratch[1];
    uint8_t *out = (hdr->len > 0) ? plain : scratch;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 128);
    if (ret == 0) {
        ret = mbedtls_gcm_auth_decrypt(&gcm, hdr->len, nonce, OTA_CRYPTO_NONCE_LEN,
                                       in, OTA_HDR_LEN, tag, OTA_CRYPTO_TAG_LEN,
                                       ct, out);
    }
    mbedtls_gcm_free(&gcm);
    if (ret != 0) {
        return ESP_ERR_INVALID_ARG;   /* tag invalido: descartar */
    }

    uint32_t crc = 0;
    ota_crc32(out, hdr->len, &crc);
    if (crc != hdr->crc32) {
        return ESP_ERR_INVALID_CRC;
    }
    if (plain_len != NULL) {
        *plain_len = hdr->len;
    }
    return ESP_OK;
}
