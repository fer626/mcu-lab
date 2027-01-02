/* ota_receiver.c - A3: receptor OTA idempotente en ESP32-C3.
 *
 * Escribe SOLO la particion inactiva (una sola fuente de escritura) y guarda
 * el progreso en NVS. La politica de ACK/NACK/offset esta en protocol_ota.c.
 */
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "nvs.h"

#include "ota_crypto.h"
#include "ota_receiver.h"
#include "protocol_ota.h"

static const char *TAG = "ota_rx";
static const char *NVS_OTA = "ota";

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (dst_size == 0) return;
    size_t n = strlen(src);
    if (n >= dst_size) n = dst_size - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static esp_err_t nvs_save_state(const ota_receiver_t *r)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_OTA, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    if ((err = nvs_set_blob(h, "session", r->st.session_id, OTA_SESSION_LEN)) == ESP_OK &&
        (err = nvs_set_u32(h, "offset", r->st.offset)) == ESP_OK &&
        (err = nvs_set_u32(h, "total", r->st.total_len)) == ESP_OK &&
        (err = nvs_set_u32(h, "last_seq", r->st.last_seq)) == ESP_OK &&
        (err = nvs_set_u32(h, "state", (uint32_t)r->st.state)) == ESP_OK &&
        (err = nvs_set_blob(h, "sha", r->st.sha256, 32)) == ESP_OK &&
        (err = nvs_set_blob(h, "version", r->st.fw_version, OTA_VERSION_LEN)) == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static void nvs_clear_state(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_OTA, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, "session");
    nvs_erase_key(h, "offset");
    nvs_erase_key(h, "total");
    nvs_erase_key(h, "last_seq");
    nvs_erase_key(h, "state");
    nvs_erase_key(h, "sha");
    nvs_erase_key(h, "version");
    nvs_commit(h);
    nvs_close(h);
}

static esp_err_t nvs_load_u32(nvs_handle_t h, const char *key, uint32_t *out)
{
    size_t len = sizeof(*out);
    return nvs_get_u32(h, key, out) == ESP_OK && len == sizeof(*out) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static esp_err_t nvs_load_blob(nvs_handle_t h, const char *key, void *buf, size_t want)
{
    size_t len = want;
    return nvs_get_blob(h, key, buf, &len) == ESP_OK && len == want ? ESP_OK : ESP_ERR_NOT_FOUND;
}

/* Reconstruye el SHA-256 incremental leyendo los bytes ya escritos de la
 * particion inactiva; asi no hace falta persistir el estado interno del hash. */
static esp_err_t rebuild_sha(const esp_partition_t *part, uint32_t offset,
                             ota_sha256_ctx_t *ctx)
{
    uint8_t buf[256];
    ota_sha256_init(ctx);
    for (uint32_t pos = 0; pos < offset; pos += sizeof(buf)) {
        size_t n = offset - pos;
        if (n > sizeof(buf)) n = sizeof(buf);
        esp_err_t err = esp_partition_read(part, pos, buf, n);
        if (err != ESP_OK) return err;
        ota_sha256_update(ctx, buf, n);
    }
    return ESP_OK;
}

esp_err_t ota_receiver_init(ota_receiver_t *r, uint8_t device_id, const char *role_name)
{
    memset(r, 0, sizeof(*r));
    r->device_id = device_id;
    copy_str(r->role_name, sizeof(r->role_name), role_name ? role_name : "c3");
    ota_receiver_state_t *s = &r->st;
    ota_rx_state_init(s);

    nvs_handle_t h;
    if (nvs_open(NVS_OTA, NVS_READONLY, &h) == ESP_OK) {
        uint32_t state = OTA_RX_IDLE;
        if (nvs_load_u32(h, "state", &state) == ESP_OK &&
            state == OTA_RX_RECEIVING) {
            ota_receiver_state_t cand;
            ota_rx_state_init(&cand);
            cand.state = OTA_RX_RECEIVING;
            if (nvs_load_blob(h, "session", cand.session_id, OTA_SESSION_LEN) == ESP_OK &&
                nvs_load_u32(h, "offset", &cand.offset) == ESP_OK &&
                nvs_load_u32(h, "total", &cand.total_len) == ESP_OK &&
                nvs_load_u32(h, "last_seq", &cand.last_seq) == ESP_OK &&
                nvs_load_blob(h, "sha", cand.sha256, 32) == ESP_OK &&
                nvs_load_blob(h, "version", cand.fw_version, OTA_VERSION_LEN) == ESP_OK &&
                cand.offset <= cand.total_len && cand.total_len <= OTA_MAX_APP_BYTES) {
                const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
                if (part != NULL && rebuild_sha(part, cand.offset, &r->sha) == ESP_OK) {
                    *s = cand;
                    r->active = true;
                    ESP_LOGW(TAG, "sesion OTA reanudable: offset=%u/%u seq=%u",
                             (unsigned)s->offset, (unsigned)s->total_len,
                             (unsigned)s->last_seq);
                } else {
                    nvs_clear_state();
                }
            } else {
                nvs_clear_state();
            }
        } else if (state == OTA_RX_COMMITTING || state == OTA_RX_BOOT_TEST) {
            /* Un commit interrumpido no deja imagen valida: limpiar. */
            nvs_clear_state();
        }
        nvs_close(h);
    }
    return ESP_OK;
}

void ota_receiver_boot_check(ota_receiver_t *r)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *invalid = esp_ota_get_last_invalid_partition();
    if (running != NULL && invalid != NULL &&
        running->address == invalid->address) {
        r->rollback_detected = true;
        ESP_LOGW(TAG, "ROLLBACK detectado: bootloader volvio a la ranura anterior");
    }

    esp_ota_img_states_t state;
    if (running != NULL &&
        esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "auto-test OK: imagen OTA confirmada (rollback cancelado)");
        } else {
            ESP_LOGE(TAG, "no se pudo confirmar imagen OTA: %s", esp_err_to_name(err));
            r->rollback_detected = true;
        }
    }
    if (!r->active) {
        nvs_clear_state();
    }
}

bool ota_receiver_active(const ota_receiver_t *r)
{
    return r->active && r->st.state == OTA_RX_RECEIVING;
}

static void make_reply(const ota_receiver_t *r, const ota_hdr_t *req,
                       uint8_t type, uint8_t status, uint32_t offset,
                       uint32_t seq, ota_hdr_t *out)
{
    memset(out, 0, sizeof(*out));
    out->magic = OTA_MAGIC;
    out->type = type;
    out->proto_ver = OTA_PROTOCOL_VERSION;
    out->flags = 1;
    memcpy(out->session_id, req->session_id, OTA_SESSION_LEN);
    out->seq = seq;
    out->target_ids = OTA_ROLE_BIT(r->device_id);
    out->offset = offset;
    out->len = 0;
    out->status = status;
}

static void send_reply(const ota_receiver_t *r, const ota_hdr_t *req,
                       uint8_t status, uint32_t offset, uint32_t seq,
                       const uint8_t key[16], uint8_t *ack, size_t *ack_len)
{
    ota_hdr_t reply;
    make_reply(r, req, status == OTA_ST_OK ? OTA_T_ACK : OTA_T_NACK,
               status, offset, seq, &reply);
    if (ota_frame_seal(key, r->device_id, seq, &reply, NULL, 0,
                       ack, ack_len) != ESP_OK) {
        *ack_len = 0;
    }
}

esp_err_t ota_receiver_handle(ota_receiver_t *r, const uint8_t *frame, size_t len,
                              const uint8_t key[16], uint32_t *tx_seq,
                              uint8_t *ack, size_t *ack_len)
{
    ota_hdr_t h;
    uint8_t plain[OTA_CHUNK_PAYLOAD];
    size_t plain_len = 0;
    *ack_len = 0;

    if (key == NULL || tx_seq == NULL || ack == NULL || ack_len == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ota_frame_open(key, frame, len, &h, plain, &plain_len) != ESP_OK) {
        ESP_LOGW(TAG, "trama OTA no autentica o CRC invalido (%u bytes)", (unsigned)len);
        return ESP_ERR_INVALID_ARG;
    }
    if (h.type != OTA_T_BEGIN && h.type != OTA_T_CHUNK && h.type != OTA_T_END) {
        return ESP_OK;   /* ACK/NACK/STATUS no se procesan en el nodo */
    }

    uint8_t status = OTA_ST_BAD_SESSION;
    uint32_t offset = r->st.offset;
    ota_meta_t meta;
    memset(&meta, 0, sizeof(meta));

    if (h.type == OTA_T_BEGIN) {
        if (plain_len != OTA_META_LEN || ota_meta_decode(plain, &meta) != 0) {
            status = OTA_ST_BAD_CRC;
        } else {
            int rc = ota_receiver_begin(&r->st, &h, &meta, OTA_ROLE_BIT(r->device_id),
                                        OTA_MAX_APP_BYTES, &status, &offset);
            if (status == OTA_ST_OK) {
                const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
                if (part == NULL) {
                    status = OTA_ST_NO_PARTITION;
                    ota_rx_state_init(&r->st);
                    offset = 0;
                } else if (offset == 0) {
                    esp_err_t err = esp_partition_erase_range(part, 0, part->size);
                    if (err != ESP_OK) {
                        ESP_LOGE(TAG, "erase particion inactiva: %s", esp_err_to_name(err));
                        status = OTA_ST_NO_PARTITION;
                        ota_rx_state_init(&r->st);
                    } else {
                        ota_sha256_init(&r->sha);
                        r->chunks_since_save = 0;
                        r->active = true;
                        ESP_LOGI(TAG, "OTA BEGIN session=%02x%02x%02x%02x%02x%02x%02x%02x total=%u ver=%s",
                                 h.session_id[0], h.session_id[1], h.session_id[2], h.session_id[3],
                                 h.session_id[4], h.session_id[5], h.session_id[6], h.session_id[7],
                                 (unsigned)meta.total_len, meta.fw_version);
                    }
                } else {
                    if (rebuild_sha(part, offset, &r->sha) != ESP_OK) {
                        status = OTA_ST_NO_PARTITION;
                        ota_rx_state_init(&r->st);
                        offset = 0;
                    } else {
                        r->active = true;
                        ESP_LOGW(TAG, "OTA reanudado desde offset=%u", (unsigned)offset);
                    }
                }
                if (status == OTA_ST_OK) {
                    nvs_save_state(r);
                }
            }
            (void)rc;
        }
    } else if (h.type == OTA_T_CHUNK) {
        int rc = ota_receiver_chunk(&r->st, &h, plain, &offset, &status);
        if (rc == 1) {
            const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
            if (part == NULL || esp_partition_write(part, h.offset, plain, h.len) != ESP_OK) {
                status = OTA_ST_NO_PARTITION;
                offset = h.offset;
            } else {
                ota_sha256_update(&r->sha, plain, h.len);
                r->chunks_since_save++;
                if (r->chunks_since_save >= OTA_NVS_SAVE_EVERY) {
                    r->chunks_since_save = 0;
                    nvs_save_state(r);
                }
            }
        }
    } else { /* OTA_T_END */
        ota_sha256_ctx_t tmp = r->sha;
        uint8_t computed[32];
        ota_sha256_final(&tmp, computed);
        if (plain_len != OTA_META_LEN || ota_meta_decode(plain, &meta) != 0) {
            status = OTA_ST_BAD_CRC;
        } else {
            ota_receiver_end(&r->st, &h, &meta, computed, &status);
        }
        if (status == OTA_ST_OK) {
            const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
            esp_ota_handle_t ota_handle = 0;
            /* esp_ota_begin(part, 0, ...) BORRA la particion entera en
             * ESP-IDF 5.5; esp_ota_resume conserva la imagen ya escrita por
             * esp_partition_write y permite validarla con esp_ota_end. */
            if (part == NULL ||
                esp_ota_resume(part, 0, r->st.total_len, &ota_handle) != ESP_OK ||
                esp_ota_end(ota_handle) != ESP_OK ||
                esp_ota_set_boot_partition(part) != ESP_OK) {
                ESP_LOGE(TAG, "commit OTA fallido");
                status = OTA_ST_NO_PARTITION;
                ota_rx_state_init(&r->st);
                r->active = false;
            } else {
                nvs_save_state(r);
                ESP_LOGI(TAG, "OTA END OK: arrancando nueva imagen");
            }
        }
    }

    (*tx_seq)++;
    send_reply(r, &h, status, offset, *tx_seq, key, ack, ack_len);

    if (h.type == OTA_T_END && status == OTA_ST_OK) {
        /* NUNCA reiniciar aqui: el ACK sellado todavia no salio por
         * radio (lo envia el llamador al retornar). Marcar y dejar que
         * node_task transmita, espere y recien entonces reinicie. */
        r->restart_pending = true;
    }
    return ESP_OK;
}
