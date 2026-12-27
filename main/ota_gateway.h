/* ota_gateway.h - A4: gateway OTA en el hub S3.
 *
 * Descarga manifest.json + app.bin del `neko-cli ota serve` por HTTP LAN y
 * los reenvia por ESP-NOW al C3 con el protocolo v2 (ACK/NACK/reanudacion).
 * No decide offsets ni idempotencia: eso vive en protocol_ota.c (C3) y en el
 * bucle de reanudacion de abajo, que solo reacciona a los ACK/NACK recibidos.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "protocol_ota.h"

#define OTA_GW_URL_LEN  192
#define OTA_GW_ACK_TIMEOUT_MS  800
#define OTA_GW_MAX_RETRIES     6
#define OTA_GW_CHUNK_DELAY_MS  8

typedef void (*ota_progress_cb_t)(int percent, const char *stage, void *ctx);
typedef esp_err_t (*ota_send_cb_t)(const uint8_t *frame, size_t len, void *ctx);

typedef struct {
    uint8_t             target_id;      /* NODE_TINACO / NODE_BOMBA / NODE_CISTERNA */
    const uint8_t      *key;            /* clave AES-128 de rol (16 B) */
    uint32_t            tx_seq;
    uint32_t            ack_seq;        /* ultimo seq ACK/NACK del nodo */
    uint8_t             ack_type;
    uint8_t             ack_status;
    uint32_t            ack_offset;
    bool                busy;
    ota_progress_cb_t   progress;
    void               *progress_ctx;
    ota_send_cb_t       send;
    void               *send_ctx;
    SemaphoreHandle_t   lock;
} ota_gateway_t;

esp_err_t ota_gateway_init(ota_gateway_t *gw, uint8_t target_id, const uint8_t key[16],
                           ota_progress_cb_t progress, void *progress_ctx,
                           ota_send_cb_t send, void *send_ctx);

/* Selecciona el rol destino y su clave antes de iniciar una transferencia. */
void ota_gateway_set_target(ota_gateway_t *gw, uint8_t target_id, const uint8_t key[16]);

/* Procesa OTA_ACK / OTA_NACK / OTA_STATUS cifrados del nodo. */
esp_err_t ota_gateway_on_frame(ota_gateway_t *gw, const uint8_t *frame, size_t len);

/* Arranca una transferencia completa desde base_url (sin barra final). */
esp_err_t ota_gateway_start(ota_gateway_t *gw, const char *base_url);

bool ota_gateway_busy(const ota_gateway_t *gw);
