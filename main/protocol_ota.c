/* protocol_ota.c - protocolo OTA v2 puro (C11 estandar, sin ESP-IDF).
 * Todas las decisiones de framing, CRC32/SHA-256, idempotencia y reanudacion
 * viven aqui; ota_receiver.c y ota_gateway.c solo ejecutan E/S.
 */
#include "protocol_ota.h"
#include <string.h>

/* ------------------------------- CRC32 ---------------------------------- */

void ota_crc32(const uint8_t *data, size_t len, uint32_t *out)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    *out = crc ^ 0xFFFFFFFFu;
}

/* ------------------------------ SHA-256 ---------------------------------- */

static const uint32_t K256[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u,
};

static uint32_t rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32 - n));
}

static void sha256_block(uint32_t st[8], const uint8_t block[64])
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[4*i] << 24) | ((uint32_t)block[4*i+1] << 16)
             | ((uint32_t)block[4*i+2] << 8) | (uint32_t)block[4*i+3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i-15], 7) ^ rotr32(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = rotr32(w[i-2], 17) ^ rotr32(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d;
    st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

void ota_sha256_init(ota_sha256_ctx_t *c)
{
    static const uint32_t init[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u,
    };
    memcpy(c->state, init, sizeof(init));
    c->bitlen = 0;
    c->buflen = 0;
}

void ota_sha256_update(ota_sha256_ctx_t *c, const uint8_t *data, size_t len)
{
    c->bitlen += (uint64_t)len * 8u;
    if (c->buflen > 0) {
        size_t take = 64 - c->buflen;
        if (take > len) take = len;
        memcpy(c->buf + c->buflen, data, take);
        c->buflen += take;
        data += take;
        len -= take;
        if (c->buflen == 64) {
            sha256_block(c->state, c->buf);
            c->buflen = 0;
        }
    }
    while (len >= 64) {
        sha256_block(c->state, data);
        data += 64;
        len -= 64;
    }
    if (len > 0) {
        memcpy(c->buf, data, len);
        c->buflen = len;
    }
}

void ota_sha256_final(ota_sha256_ctx_t *c, uint8_t out[32])
{
    uint64_t bits = c->bitlen;
    c->buf[c->buflen++] = 0x80;
    if (c->buflen > 56) {
        memset(c->buf + c->buflen, 0, 64 - c->buflen);
        sha256_block(c->state, c->buf);
        c->buflen = 0;
    }
    memset(c->buf + c->buflen, 0, 56 - c->buflen);
    for (int i = 0; i < 8; i++) {
        c->buf[56 + i] = (uint8_t)(bits >> (56 - 8*i));
    }
    sha256_block(c->state, c->buf);
    for (int i = 0; i < 8; i++) {
        out[4*i]   = (uint8_t)(c->state[i] >> 24);
        out[4*i+1] = (uint8_t)(c->state[i] >> 16);
        out[4*i+2] = (uint8_t)(c->state[i] >> 8);
        out[4*i+3] = (uint8_t)c->state[i];
    }
}

void ota_sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    ota_sha256_ctx_t c;
    ota_sha256_init(&c);
    ota_sha256_update(&c, data, len);
    ota_sha256_final(&c, out);
}

/* ------------------------------- framing --------------------------------- */

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}
static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

void ota_hdr_encode(const ota_hdr_t *h, uint8_t out[OTA_HDR_LEN])
{
    out[0] = h->magic; out[1] = h->type; out[2] = h->proto_ver; out[3] = h->flags;
    memcpy(out + 4, h->session_id, OTA_SESSION_LEN);
    wr32(out + 12, h->seq);
    wr32(out + 16, h->target_ids);
    wr32(out + 20, h->offset);
    wr16(out + 24, h->len);
    wr32(out + 26, h->crc32);
    out[30] = h->status;
    out[31] = 0;
}

int ota_hdr_decode(const uint8_t in[OTA_HDR_LEN], ota_hdr_t *out)
{
    if (in[0] != OTA_MAGIC || in[2] != OTA_PROTOCOL_VERSION || in[31] != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->magic = in[0]; out->type = in[1]; out->proto_ver = in[2]; out->flags = in[3];
    memcpy(out->session_id, in + 4, OTA_SESSION_LEN);
    out->seq = rd32(in + 12);
    out->target_ids = rd32(in + 16);
    out->offset = rd32(in + 20);
    out->len = rd16(in + 24);
    out->crc32 = rd32(in + 26);
    out->status = in[30];
    if (out->len > OTA_CHUNK_PAYLOAD) {
        return -1;
    }
    return 0;
}

size_t ota_frame_size(uint16_t len)
{
    return OTA_HDR_LEN + OTA_NONCE_LEN + (size_t)len + OTA_TAG_LEN;
}

void ota_meta_encode(const ota_meta_t *m, uint8_t out[OTA_META_LEN])
{
    wr32(out, m->total_len);
    memcpy(out + 4, m->sha256, 32);
    memcpy(out + 36, m->fw_version, OTA_VERSION_LEN);
}

int ota_meta_decode(const uint8_t in[OTA_META_LEN], ota_meta_t *out)
{
    memset(out, 0, sizeof(*out));
    out->total_len = rd32(in);
    memcpy(out->sha256, in + 4, 32);
    memcpy(out->fw_version, in + 36, OTA_VERSION_LEN);
    if (out->total_len == 0 || out->fw_version[OTA_VERSION_LEN - 1] != '\0') {
        return -1;
    }
    return 0;
}

void ota_session_from_meta(const uint8_t sha256[32], const char fw_version[OTA_VERSION_LEN],
                           uint8_t out[OTA_SESSION_LEN])
{
    ota_sha256_ctx_t c;
    uint8_t digest[32];
    ota_sha256_init(&c);
    ota_sha256_update(&c, sha256, 32);
    ota_sha256_update(&c, (const uint8_t *)fw_version, OTA_VERSION_LEN);
    ota_sha256_final(&c, digest);
    memcpy(out, digest, OTA_SESSION_LEN);
}

/* ------------------------------ receptor --------------------------------- */

void ota_rx_state_init(ota_receiver_state_t *s)
{
    memset(s, 0, sizeof(*s));
    s->state = OTA_RX_IDLE;
}

static int hdr_fail(uint32_t offset, uint8_t status,
                    uint32_t *out_offset, uint8_t *out_status)
{
    *out_status = status;
    *out_offset = offset;
    return -1;
}

int ota_receiver_begin(ota_receiver_state_t *s, const ota_hdr_t *h, const ota_meta_t *m,
                       uint8_t my_role_bit, uint32_t max_len,
                       uint8_t *out_status, uint32_t *out_offset)
{
    uint8_t mraw[OTA_META_LEN];
    uint8_t expected[OTA_SESSION_LEN];
    uint32_t crc = 0;
    ota_meta_t decoded;

    if (h->type != OTA_T_BEGIN || h->len != OTA_META_LEN) {
        return hdr_fail(0, OTA_ST_BAD_SESSION, out_offset, out_status);
    }
    if (my_role_bit == 0 || (h->target_ids & my_role_bit) == 0) {
        return hdr_fail(0, OTA_ST_BAD_TARGET, out_offset, out_status);
    }
    ota_meta_encode(m, mraw);
    ota_crc32(mraw, sizeof(mraw), &crc);
    if (h->crc32 != crc || ota_meta_decode(mraw, &decoded) != 0 ||
        memcmp(&decoded, m, sizeof(decoded)) != 0) {
        return hdr_fail(0, OTA_ST_BAD_CRC, out_offset, out_status);
    }
    ota_session_from_meta(m->sha256, m->fw_version, expected);
    if (memcmp(expected, h->session_id, OTA_SESSION_LEN) != 0) {
        return hdr_fail(0, OTA_ST_BAD_SESSION, out_offset, out_status);
    }
    if (m->total_len > max_len) {
        return hdr_fail(0, OTA_ST_TOO_LARGE, out_offset, out_status);
    }
    if (s->state == OTA_RX_COMMITTING) {
        return hdr_fail(0, OTA_ST_BUSY, out_offset, out_status);
    }
    if (s->state == OTA_RX_RECEIVING &&
        memcmp(s->session_id, h->session_id, OTA_SESSION_LEN) == 0) {
        /* Mismo session_id: replay dentro de la sesion y reanudacion. */
        if (s->last_seq != 0 && h->seq < s->last_seq) {
            return hdr_fail(s->offset, OTA_ST_BAD_SESSION, out_offset, out_status);
        }
        if (s->total_len != m->total_len || memcmp(s->sha256, m->sha256, 32) != 0) {
            return hdr_fail(s->offset, OTA_ST_BAD_SESSION, out_offset, out_status);
        }
        s->last_seq = h->seq;
        *out_status = OTA_ST_OK;
        *out_offset = s->offset;
        return 0;
    }
    /* Sesion distinta (estado IDLE o una sesion anterior abortada en
     * RECEIVING): la nueva transferencia descarta la vieja y empieza
     * de cero. Sin esto, un BEGIN rechazado dejaria al nodo secuestrado
     * con NACK BUSY para siempre (solo cable lo despertaria). */

    s->state = OTA_RX_RECEIVING;
    memcpy(s->session_id, h->session_id, OTA_SESSION_LEN);
    s->total_len = m->total_len;
    s->offset = 0;
    s->last_seq = h->seq;
    memcpy(s->sha256, m->sha256, 32);
    memcpy(s->fw_version, m->fw_version, OTA_VERSION_LEN);
    *out_status = OTA_ST_OK;
    *out_offset = 0;
    return 0;
}

int ota_receiver_chunk(ota_receiver_state_t *s, const ota_hdr_t *h, const uint8_t *plain,
                       uint32_t *out_ack_offset, uint8_t *out_status)
{
    uint32_t crc = 0;

    if (h->type != OTA_T_CHUNK || s->state != OTA_RX_RECEIVING ||
        memcmp(s->session_id, h->session_id, OTA_SESSION_LEN) != 0) {
        return hdr_fail(s->offset, OTA_ST_BAD_SESSION, out_ack_offset, out_status);
    }
    if (s->last_seq != 0 && h->seq < s->last_seq) {
        return hdr_fail(s->offset, OTA_ST_BAD_SESSION, out_ack_offset, out_status);
    }
    if (h->len == 0 || h->len > OTA_CHUNK_PAYLOAD ||
        h->offset > s->total_len || (uint64_t)h->offset + h->len > s->total_len) {
        return hdr_fail(s->offset, OTA_ST_BAD_OFFSET, out_ack_offset, out_status);
    }
    ota_crc32(plain, h->len, &crc);
    if (crc != h->crc32) {
        return hdr_fail(s->offset, OTA_ST_BAD_CRC, out_ack_offset, out_status);
    }
    if (h->offset < s->offset) {
        if ((uint64_t)h->offset + h->len <= s->offset) {
            /* Duplicado ya escrito: ACK sin reescribir. */
            s->last_seq = h->seq;
            *out_status = OTA_ST_OK;
            *out_ack_offset = s->offset;
            return 0;
        }
        return hdr_fail(s->offset, OTA_ST_BAD_OFFSET, out_ack_offset, out_status);
    }
    if (h->offset > s->offset) {
        return hdr_fail(s->offset, OTA_ST_BAD_OFFSET, out_ack_offset, out_status);
    }

    /* h->offset == s->offset: unico punto que avanza el estado. */
    s->offset += h->len;
    s->last_seq = h->seq;
    *out_status = OTA_ST_OK;
    *out_ack_offset = s->offset;
    return 1;
}

int ota_receiver_end(ota_receiver_state_t *s, const ota_hdr_t *h, const ota_meta_t *m,
                     const uint8_t computed_sha256[32], uint8_t *out_status)
{
    uint8_t mraw[OTA_META_LEN];
    uint32_t crc = 0;

    if (h->type != OTA_T_END || h->len != OTA_META_LEN ||
        s->state != OTA_RX_RECEIVING ||
        memcmp(s->session_id, h->session_id, OTA_SESSION_LEN) != 0) {
        *out_status = OTA_ST_BAD_SESSION;
        return -1;
    }
    ota_meta_encode(m, mraw);
    ota_crc32(mraw, sizeof(mraw), &crc);
    if (h->crc32 != crc || m->total_len != s->total_len ||
        memcmp(m->sha256, s->sha256, 32) != 0 ||
        memcmp(m->fw_version, s->fw_version, OTA_VERSION_LEN) != 0) {
        *out_status = OTA_ST_BAD_SESSION;
        return -1;
    }
    if (s->offset != m->total_len || memcmp(computed_sha256, m->sha256, 32) != 0) {
        *out_status = OTA_ST_BAD_SHA256;
        return -1;
    }
    s->state = OTA_RX_COMMITTING;
    *out_status = OTA_ST_OK;
    return 0;
}
