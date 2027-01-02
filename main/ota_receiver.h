/* ota_receiver.h - A3: receptor OTA en el nodo C3 (ESP-IDF).
 *
 * Unico writer de la particion inactiva y del estado OTA persistido en NVS.
 * Las decisiones (ACK/NACK, offset, idempotencia) viven en protocol_ota.c.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "protocol_ota.h"

#define OTA_MAX_APP_BYTES   0x1E0000u   /* tamano de ota_0/ota_1 en partitions_ota.csv */
#define OTA_NVS_SAVE_EVERY  4           /* commit de offset cada 4 chunks */

typedef struct {
    uint8_t              device_id;
    char                 role_name[16];
    ota_receiver_state_t st;
    ota_sha256_ctx_t     sha;
    uint16_t             chunks_since_save;
    bool                 active;
    bool                 rollback_detected;
    /* END committeado: el llamador debe enviar el ACK final por radio y
     * recien entonces reiniciar (el reinicio NUNCA ocurre dentro del
     * handler o el ACK no saldria jamas). */
    bool                 restart_pending;
} ota_receiver_t;

/* Carga identidad y estado OTA desde NVS; restaura el SHA por relectura si
 * hay una sesion reanudable. */
esp_err_t ota_receiver_init(ota_receiver_t *r, uint8_t device_id, const char *role_name);

/* Al arrancar: confirma la imagen si esta PENDING_VERIFY y detecta rollback. */
void ota_receiver_boot_check(ota_receiver_t *r);

/* Procesa una trama OTA cifrada y genera OTA_ACK / OTA_NACK en `ack`.
 * `tx_seq` es el contador persistido del nodo para sus propios envios. */
esp_err_t ota_receiver_handle(ota_receiver_t *r, const uint8_t *frame, size_t len,
                              const uint8_t key[16], uint32_t *tx_seq,
                              uint8_t *ack, size_t *ack_len);

bool ota_receiver_active(const ota_receiver_t *r);
