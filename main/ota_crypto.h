/* ota_crypto.h - sello/apertura AES-128-GCM de tramas OTA v2.
 *
 * Trama: hdr[32] || nonce[12] || ct[len] || tag[16]; AAD = hdr[32].
 * La criptografia vive aqui para mantener protocol_ota.c puro (test host).
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "protocol_ota.h"

#define OTA_CRYPTO_NONCE_LEN 12
#define OTA_CRYPTO_TAG_LEN   16

esp_err_t ota_frame_seal(const uint8_t key[16], uint8_t src, uint32_t seq,
                         ota_hdr_t *hdr, const uint8_t *plain, size_t len,
                         uint8_t *out, size_t *out_len);

esp_err_t ota_frame_open(const uint8_t key[16], const uint8_t *in, size_t in_len,
                         ota_hdr_t *hdr, uint8_t *plain, size_t *plain_len);
