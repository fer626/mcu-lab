/* Test C host del protocolo OTA v2 con los vectores dorados compartidos.
 * Compilar con: cc -std=c11 -Wall -Wextra -Werror -I. -I<gen> ...
 * Sin ESP-IDF ni hardware; misma logica que tests/test_protocol_ota.py.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "main/protocol_ota.h"
#include "ota_golden.h"

#define CHECK(cond, msg) do {                                   \
    if (!(cond)) {                                              \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
        exit(1);                                                \
    }                                                           \
} while (0)

static void check_crc(const uint8_t *data, size_t len, uint32_t want)
{
    uint32_t got = 0;
    ota_crc32(data, len, &got);
    CHECK(got == want, "crc32 mismatch");
}

static ota_hdr_t hdr(uint8_t type, uint32_t seq, uint32_t offset,
                     uint16_t len, uint32_t crc, uint8_t status)
{
    ota_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.magic = OTA_MAGIC;
    h.type = type;
    h.proto_ver = OTA_PROTOCOL_VERSION;
    h.flags = 1;
    memcpy(h.session_id, OTA_GOLDEN_SESSION_ID, OTA_SESSION_LEN);
    h.seq = seq;
    h.target_ids = OTA_ROLE_BIT(1); /* tinaco */
    h.offset = offset;
    h.len = len;
    h.crc32 = crc;
    h.status = status;
    return h;
}

int main(void)
{
    uint8_t digest[32], sid[OTA_SESSION_LEN], raw[OTA_HDR_LEN];
    uint8_t meta_raw[OTA_META_LEN];
    ota_meta_t meta, meta2;
    ota_hdr_t h, h2;
    ota_receiver_state_t st;
    ota_sha256_ctx_t ctx;
    uint8_t status;
    uint32_t ack_off;
    int rc;

    /* 1. CRC32 y SHA-256 (una sola llamada e incremental) */
    check_crc(OTA_GOLDEN_META, OTA_META_LEN, OTA_GOLDEN_META_CRC32);
    check_crc(OTA_GOLDEN_APP, OTA_GOLDEN_CHUNK_SIZE, OTA_GOLDEN_CHUNK0_CRC32);
    ota_sha256(OTA_GOLDEN_APP, OTA_GOLDEN_APP_LEN, digest);
    CHECK(memcmp(digest, OTA_GOLDEN_SHA256, 32) == 0, "sha256(app)");
    for (size_t cut = 1; cut <= OTA_GOLDEN_APP_LEN; cut += 37) {
        ota_sha256_init(&ctx);
        for (size_t i = 0; i < OTA_GOLDEN_APP_LEN; i += cut) {
            size_t n = OTA_GOLDEN_APP_LEN - i;
            if (n > cut) n = cut;
            ota_sha256_update(&ctx, OTA_GOLDEN_APP + i, n);
        }
        ota_sha256_final(&ctx, digest);
        CHECK(memcmp(digest, OTA_GOLDEN_SHA256, 32) == 0, "sha256 incremental");
    }

    /* 2. Meta, session_id y cabeceras golden */
    CHECK(ota_meta_decode(OTA_GOLDEN_META, &meta) == 0, "meta_decode");
    ota_meta_encode(&meta, meta_raw);
    CHECK(memcmp(meta_raw, OTA_GOLDEN_META, OTA_META_LEN) == 0, "meta_encode");
    ota_session_from_meta(meta.sha256, meta.fw_version, sid);
    CHECK(memcmp(sid, OTA_GOLDEN_SESSION_ID, OTA_SESSION_LEN) == 0, "session_id");
    CHECK(meta.total_len == OTA_GOLDEN_APP_LEN &&
          memcmp(meta.sha256, OTA_GOLDEN_SHA256, 32) == 0 &&
          strcmp(meta.fw_version, OTA_GOLDEN_FW_VERSION) == 0, "meta fields");
    CHECK(ota_frame_size(OTA_CHUNK_PAYLOAD) == OTA_MAX_FRAME &&
          OTA_MAX_FRAME <= 250, "frame size");

    h = hdr(OTA_T_BEGIN, 1, 0, OTA_META_LEN, OTA_GOLDEN_META_CRC32, 0);
    ota_hdr_encode(&h, raw);
    CHECK(memcmp(raw, OTA_GOLDEN_BEGIN_HDR, OTA_HDR_LEN) == 0, "begin_hdr golden");
    CHECK(ota_hdr_decode(OTA_GOLDEN_BEGIN_HDR, &h2) == 0, "hdr_decode");
    ota_hdr_encode(&h2, raw);
    CHECK(memcmp(raw, OTA_GOLDEN_BEGIN_HDR, OTA_HDR_LEN) == 0, "hdr roundtrip");
    h = hdr(OTA_T_CHUNK, 2, 0, OTA_GOLDEN_CHUNK_SIZE, OTA_GOLDEN_CHUNK0_CRC32, 0);
    ota_hdr_encode(&h, raw);
    CHECK(memcmp(raw, OTA_GOLDEN_CHUNK0_HDR, OTA_HDR_LEN) == 0, "chunk0_hdr golden");

    /* 3. Transferencia completa, idempotente y reanudable */
    ota_rx_state_init(&st);
    CHECK(st.state == OTA_RX_IDLE, "init state");

    h = hdr(OTA_T_BEGIN, 1, 0, OTA_META_LEN, OTA_GOLDEN_META_CRC32, 0);
    rc = ota_receiver_begin(&st, &h, &meta, OTA_ROLE_BIT(1), 0x1E0000,
                            &status, &ack_off);
    CHECK(rc == 0 && status == OTA_ST_OK && ack_off == 0, "begin");
    CHECK(st.state == OTA_RX_RECEIVING, "state receiving");
    rc = ota_receiver_begin(&st, &h, &meta, OTA_ROLE_BIT(1), 0x1E0000,
                            &status, &ack_off);
    CHECK(rc == 0 && status == OTA_ST_OK && ack_off == 0, "begin idempotente");

    h = hdr(OTA_T_CHUNK, 10, 0, OTA_GOLDEN_CHUNK_SIZE, OTA_GOLDEN_CHUNK0_CRC32, 0);
    rc = ota_receiver_chunk(&st, &h, OTA_GOLDEN_APP, &ack_off, &status);
    CHECK(rc == 1 && status == OTA_ST_OK && ack_off == 160, "chunk0");
    rc = ota_receiver_chunk(&st, &h, OTA_GOLDEN_APP, &ack_off, &status);
    CHECK(rc == 0 && status == OTA_ST_OK && ack_off == 160, "chunk0 duplicado");

    h = hdr(OTA_T_CHUNK, 12, 320, 80, OTA_GOLDEN_CHUNK2_CRC32, 0);
    rc = ota_receiver_chunk(&st, &h, OTA_GOLDEN_APP + 320, &ack_off, &status);
    CHECK(rc == -1 && status == OTA_ST_BAD_OFFSET && ack_off == 160, "hueco");
    h = hdr(OTA_T_CHUNK, 11, 160, OTA_GOLDEN_CHUNK_SIZE, 0x1234u, 0);
    rc = ota_receiver_chunk(&st, &h, OTA_GOLDEN_APP + 160, &ack_off, &status);
    CHECK(rc == -1 && status == OTA_ST_BAD_CRC && ack_off == 160, "crc corrupto");
    h = hdr(OTA_T_CHUNK, 11, 160, OTA_GOLDEN_CHUNK_SIZE, OTA_GOLDEN_CHUNK1_CRC32, 0);
    rc = ota_receiver_chunk(&st, &h, OTA_GOLDEN_APP + 160, &ack_off, &status);
    CHECK(rc == 1 && status == OTA_ST_OK && ack_off == 320, "chunk1");

    /* Reanudacion con BEGIN de mismo session_id y seq mayor */
    h = hdr(OTA_T_BEGIN, 13, 0, OTA_META_LEN, OTA_GOLDEN_META_CRC32, 0);
    rc = ota_receiver_begin(&st, &h, &meta, OTA_ROLE_BIT(1), 0x1E0000,
                            &status, &ack_off);
    CHECK(rc == 0 && status == OTA_ST_OK && ack_off == 320, "begin reanudacion");
    h = hdr(OTA_T_CHUNK, 14, 320, 80, OTA_GOLDEN_CHUNK2_CRC32, 0);
    rc = ota_receiver_chunk(&st, &h, OTA_GOLDEN_APP + 320, &ack_off, &status);
    CHECK(rc == 1 && status == OTA_ST_OK && ack_off == OTA_GOLDEN_APP_LEN, "chunk2");

    ota_meta_decode(OTA_GOLDEN_META, &meta2);
    h = hdr(OTA_T_END, 20, OTA_GOLDEN_APP_LEN, OTA_META_LEN, OTA_GOLDEN_META_CRC32, 0);
    memset(digest, 0, sizeof(digest));
    rc = ota_receiver_end(&st, &h, &meta2, digest, &status);
    CHECK(rc == -1 && status == OTA_ST_BAD_SHA256 && st.state == OTA_RX_RECEIVING,
          "end sha invalido");
    rc = ota_receiver_end(&st, &h, &meta2, OTA_GOLDEN_SHA256, &status);
    CHECK(rc == 0 && status == OTA_ST_OK && st.state == OTA_RX_COMMITTING, "end");

    /* 4. Rechazos: target, session y tamano */
    ota_rx_state_init(&st);
    h = hdr(OTA_T_BEGIN, 1, 0, OTA_META_LEN, OTA_GOLDEN_META_CRC32, 0);
    h.target_ids = OTA_ROLE_BIT(3); /* cisterna */
    rc = ota_receiver_begin(&st, &h, &meta, OTA_ROLE_BIT(1), 0x1E0000,
                            &status, &ack_off);
    CHECK(rc == -1 && status == OTA_ST_BAD_TARGET, "target ajeno");
    h.target_ids = OTA_ROLE_BIT(1);
    memset(h.session_id, 0, OTA_SESSION_LEN);
    rc = ota_receiver_begin(&st, &h, &meta, OTA_ROLE_BIT(1), 0x1E0000,
                            &status, &ack_off);
    CHECK(rc == -1 && status == OTA_ST_BAD_SESSION, "session ajena");
    memcpy(h.session_id, OTA_GOLDEN_SESSION_ID, OTA_SESSION_LEN);
    rc = ota_receiver_begin(&st, &h, &meta, OTA_ROLE_BIT(1), 100,
                            &status, &ack_off);
    CHECK(rc == -1 && status == OTA_ST_TOO_LARGE, "app demasiado grande");

    /* 5. Sesion nueva descarta una sesion abortada (RECEIVING): el nodo
     * no puede quedar secuestrado por una transferencia a medias; solo
     * COMMITTING sigue ocupado. */
    ota_rx_state_init(&st);
    h = hdr(OTA_T_BEGIN, 1, 0, OTA_META_LEN, OTA_GOLDEN_META_CRC32, 0);
    rc = ota_receiver_begin(&st, &h, &meta, OTA_ROLE_BIT(1), 0x1E0000,
                            &status, &ack_off);
    CHECK(rc == 0 && status == OTA_ST_OK && ack_off == 0, "begin sesion A");
    h = hdr(OTA_T_CHUNK, 10, 0, OTA_GOLDEN_CHUNK_SIZE, OTA_GOLDEN_CHUNK0_CRC32, 0);
    rc = ota_receiver_chunk(&st, &h, OTA_GOLDEN_APP, &ack_off, &status);
    CHECK(rc == 1 && status == OTA_ST_OK && ack_off == 160, "chunk0 sesion A");

    {
        ota_meta_t meta_b;
        ota_hdr_t hb;
        uint8_t raw_b[OTA_META_LEN];
        uint8_t sid_b[OTA_SESSION_LEN];
        uint32_t crc_b = 0;
        ota_meta_decode(OTA_GOLDEN_META, &meta_b);
        meta_b.sha256[0] ^= 0xFF;   /* otro firmware -> otra sesion */
        ota_meta_encode(&meta_b, raw_b);
        ota_crc32(raw_b, sizeof(raw_b), &crc_b);
        ota_session_from_meta(meta_b.sha256, meta_b.fw_version, sid_b);
        hb = hdr(OTA_T_BEGIN, 2, 0, OTA_META_LEN, crc_b, 0);
        memcpy(hb.session_id, sid_b, OTA_SESSION_LEN);
        rc = ota_receiver_begin(&st, &hb, &meta_b, OTA_ROLE_BIT(1), 0x1E0000,
                                &status, &ack_off);
        CHECK(rc == 0 && status == OTA_ST_OK && ack_off == 0 && st.offset == 0,
              "begin sesion B descarta la abortada");
        hb = hdr(OTA_T_CHUNK, 3, 0, OTA_GOLDEN_CHUNK_SIZE, OTA_GOLDEN_CHUNK0_CRC32, 0);
        memcpy(hb.session_id, sid_b, OTA_SESSION_LEN);
        rc = ota_receiver_chunk(&st, &hb, OTA_GOLDEN_APP, &ack_off, &status);
        CHECK(rc == 1 && status == OTA_ST_OK && ack_off == 160, "chunk0 sesion B");
    }

    printf("OTA host test: OK (golden vectors + state machine)\n");
    return 0;
}
