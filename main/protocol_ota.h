/* protocol_ota.h - protocolo OTA v2 puro (sin ESP-IDF ni hardware).
 * Especificacion: docs/OTA-PROTOCOL.md. Unica decision de ACK/NACK y estado.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define OTA_PROTOCOL_VERSION 2
#define OTA_MAGIC            'N'
#define OTA_HDR_LEN          32
#define OTA_NONCE_LEN        12
#define OTA_TAG_LEN          16
#define OTA_CHUNK_PAYLOAD    160
#define OTA_META_LEN         52
#define OTA_MAX_FRAME        (OTA_HDR_LEN + OTA_NONCE_LEN + OTA_CHUNK_PAYLOAD + OTA_TAG_LEN)
#define OTA_SESSION_LEN      8
#define OTA_VERSION_LEN      16

/* Tipos de mensaje (1 y 2 heredados de la demo HELLO/REPLY). */
enum {
    OTA_T_HELLO   = 1,
    OTA_T_REPLY   = 2,
    OTA_T_BEGIN   = 3,
    OTA_T_CHUNK   = 4,
    OTA_T_END     = 5,
    OTA_T_ACK     = 6,
    OTA_T_NACK    = 7,
    OTA_T_STATUS  = 8,
};

/* Codigos de estado. */
enum {
    OTA_ST_OK              = 0,
    OTA_ST_BAD_SESSION     = 1,
    OTA_ST_BAD_OFFSET      = 2,
    OTA_ST_BAD_CRC         = 3,
    OTA_ST_BAD_TARGET      = 4,
    OTA_ST_BAD_SHA256      = 5,
    OTA_ST_TOO_LARGE       = 6,
    OTA_ST_BUSY            = 7,
    OTA_ST_ROLLBACK        = 8,
    OTA_ST_NO_PARTITION    = 9,
};

/* Bitmask de target_ids: bit = 1 << node_id (NODE_HUB=0, TINACO=1, BOMBA=2, CISTERNA=3). */
#define OTA_ROLE_BIT(id) (1u << (id))

/* Estados del receptor. */
enum {
    OTA_RX_IDLE      = 0,
    OTA_RX_RECEIVING = 1,
    OTA_RX_COMMITTING = 2,
    OTA_RX_BOOT_TEST = 3,
};

/* Layout identico al de la trama en el aire (32 bytes, little-endian). */
typedef struct __attribute__((packed)) {
    uint8_t  magic, type, proto_ver, flags;
    uint8_t  session_id[OTA_SESSION_LEN];
    uint32_t seq;
    uint32_t target_ids;
    uint32_t offset;
    uint16_t len;
    uint32_t crc32;
    uint8_t  status, reserved;
} ota_hdr_t;

typedef struct {
    uint32_t total_len;
    uint8_t  sha256[32];
    char     fw_version[OTA_VERSION_LEN];
} ota_meta_t;

typedef struct {
    int      state;
    uint8_t  session_id[OTA_SESSION_LEN];
    uint32_t total_len;
    uint32_t offset;
    uint32_t last_seq;
    uint8_t  sha256[32];
    char     fw_version[OTA_VERSION_LEN];
} ota_receiver_state_t;

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    size_t   buflen;
} ota_sha256_ctx_t;

void ota_crc32(const uint8_t *data, size_t len, uint32_t *out);
void ota_sha256_init(ota_sha256_ctx_t *c);
void ota_sha256_update(ota_sha256_ctx_t *c, const uint8_t *data, size_t len);
void ota_sha256_final(ota_sha256_ctx_t *c, uint8_t out[32]);
void ota_sha256(const uint8_t *data, size_t len, uint8_t out[32]);
void ota_session_from_meta(const uint8_t sha256[32], const char fw_version[OTA_VERSION_LEN],
                           uint8_t out[OTA_SESSION_LEN]);

void ota_hdr_encode(const ota_hdr_t *h, uint8_t out[OTA_HDR_LEN]);
int  ota_hdr_decode(const uint8_t in[OTA_HDR_LEN], ota_hdr_t *out);
size_t ota_frame_size(uint16_t len);

void ota_meta_encode(const ota_meta_t *m, uint8_t out[OTA_META_LEN]);
int  ota_meta_decode(const uint8_t in[OTA_META_LEN], ota_meta_t *out);

void ota_rx_state_init(ota_receiver_state_t *s);

/* Devuelve 1 si el llamador debe escribir el chunk, 0 si aceptado sin escribir
 * (BEGIN reanudado o chunk duplicado), -1 si rechazado (out_status = codigo). */
int ota_receiver_begin(ota_receiver_state_t *s, const ota_hdr_t *h, const ota_meta_t *m,
                       uint8_t my_role_bit, uint32_t max_len,
                       uint8_t *out_status, uint32_t *out_offset);
int ota_receiver_chunk(ota_receiver_state_t *s, const ota_hdr_t *h, const uint8_t *plain,
                       uint32_t *out_ack_offset, uint8_t *out_status);
int ota_receiver_end(ota_receiver_state_t *s, const ota_hdr_t *h, const ota_meta_t *m,
                     const uint8_t computed_sha256[32], uint8_t *out_status);
