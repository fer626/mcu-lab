/* ota_gateway.c - A4: gateway OTA en ESP32-S3 (HTTP LAN -> ESP-NOW).
 *
 * Consume manifest.json + app.bin de `neko-cli ota serve` y reenvia chunks
 * autenticados al C3. La reanudacion se rige por el offset de los OTA_ACK/NACK
 * del receptor; este modulo solo envia y reacciona.
 */
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "ota_crypto.h"
#include "ota_gateway.h"
#include "ota_receiver.h"
#include "protocol.h"

static const char *TAG = "ota_gw";
#define MANIFEST_MAX  8192

esp_err_t ota_gateway_init(ota_gateway_t *gw, uint8_t target_id, const uint8_t key[16],
                           ota_progress_cb_t progress, void *progress_ctx,
                           ota_send_cb_t send, void *send_ctx)
{
    if (gw == NULL || key == NULL || send == NULL) return ESP_ERR_INVALID_ARG;
    memset(gw, 0, sizeof(*gw));
    gw->target_id = target_id;
    gw->key = key;
    gw->progress = progress;
    gw->progress_ctx = progress_ctx;
    gw->send = send;
    gw->send_ctx = send_ctx;
    gw->lock = xSemaphoreCreateMutex();
    return gw->lock != NULL ? ESP_OK : ESP_ERR_NO_MEM;
}

void ota_gateway_set_target(ota_gateway_t *gw, uint8_t target_id, const uint8_t key[16])
{
    if (gw == NULL || key == NULL || gw->lock == NULL) return;
    xSemaphoreTake(gw->lock, portMAX_DELAY);
    gw->target_id = target_id;
    gw->key = key;
    xSemaphoreGive(gw->lock);
}

bool ota_gateway_busy(const ota_gateway_t *gw)
{
    if (gw == NULL) return false;
    bool busy;
    xSemaphoreTake(gw->lock, portMAX_DELAY);
    busy = gw->busy;
    xSemaphoreGive(gw->lock);
    return busy;
}

esp_err_t ota_gateway_on_frame(ota_gateway_t *gw, const uint8_t *frame, size_t len)
{
    ota_hdr_t h;
    uint8_t plain[OTA_CHUNK_PAYLOAD];
    size_t plain_len = 0;

    xSemaphoreTake(gw->lock, portMAX_DELAY);
    const uint8_t *key = gw->key;
    xSemaphoreGive(gw->lock);

    if (key == NULL || ota_frame_open(key, frame, len, &h, plain, &plain_len) != ESP_OK) {
        ESP_LOGW(TAG, "ACK/NACK no autentico");
        return ESP_ERR_INVALID_ARG;
    }
    if (h.type != OTA_T_ACK && h.type != OTA_T_NACK && h.type != OTA_T_STATUS) {
        return ESP_OK;
    }

    bool rollback = false;
    xSemaphoreTake(gw->lock, portMAX_DELAY);
    if (h.seq > gw->ack_seq) {   /* seq monotono por emisor, monotonia estricta */
        gw->ack_seq = h.seq;
        gw->ack_type = h.type;
        gw->ack_status = h.status;
        gw->ack_offset = h.offset;
        rollback = (h.type == OTA_T_STATUS && h.status == OTA_ST_ROLLBACK);
    }
    xSemaphoreGive(gw->lock);

    if (rollback) {
        ESP_LOGW(TAG, "ROLLBACK_DETECTED reportado por el nodo");
        if (gw->progress != NULL) {
            gw->progress(-1, "rollback", gw->progress_ctx);
        }
    } else {
        ESP_LOGD(TAG, "%s status=%u offset=%u seq=%u",
                 h.type == OTA_T_ACK ? "ACK" : "NACK",
                 h.status, (unsigned)h.offset, (unsigned)h.seq);
    }
    return ESP_OK;
}

static esp_err_t http_get_init(esp_http_client_handle_t *out, const char *url)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 8000,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c == NULL) return ESP_FAIL;
    esp_err_t err = esp_http_client_open(c, 0);
    if (err == ESP_OK) {
        /* fetch_headers devuelve el Content-Length (positivo en un GET
         * correcto), no un esp_err_t: solo negativo es error. */
        if (esp_http_client_fetch_headers(c) < 0) {
            err = ESP_FAIL;
        }
    }
    if (err != ESP_OK || esp_http_client_get_status_code(c) != 200) {
        ESP_LOGE(TAG, "HTTP GET %s fallo: %s (status=%d)", url,
                 esp_err_to_name(err), esp_http_client_get_status_code(c));
        esp_http_client_cleanup(c);
        return ESP_FAIL;
    }
    *out = c;
    return ESP_OK;
}

static int read_some(esp_http_client_handle_t c, uint8_t *buf, size_t want)
{
    int total = 0;
    while ((size_t)total < want) {
        int n = esp_http_client_read(c, (char *)buf + total, (int)(want - total));
        if (n <= 0) break;
        total += n;
    }
    return total;
}

static int hex_val(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static bool hex_to_bytes(const char *hex, uint8_t *out, size_t n)
{
    if (hex == NULL || strlen(hex) != n * 2) return false;
    for (size_t i = 0; i < n; i++) {
        int hi = hex_val(hex[2*i]), lo = hex_val(hex[2*i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

typedef struct {
    char     app_path[128];
    uint8_t  sha256[32];
    char     version[OTA_VERSION_LEN];
} ota_manifest_info_t;

static bool parse_manifest(const char *text, ota_manifest_info_t *info)
{
    cJSON *root = cJSON_Parse(text);
    if (root == NULL) return false;
    bool ok = false;

    const cJSON *version = cJSON_GetObjectItemCaseSensitive(root, "version");
    if (cJSON_IsString(version) && version->valuestring != NULL) {
        size_t vl = strlen(version->valuestring);
        if (vl >= OTA_VERSION_LEN) vl = OTA_VERSION_LEN - 1;
        memcpy(info->version, version->valuestring, vl);
        ok = true;
    }

    const cJSON *targets = cJSON_GetObjectItemCaseSensitive(root, "targets");
    if (ok && cJSON_IsArray(targets)) {
        ok = false;
        const cJSON *t = NULL;
        cJSON_ArrayForEach(t, targets) {
            const cJSON *chip = cJSON_GetObjectItemCaseSensitive(t, "chip");
            if (!cJSON_IsString(chip) || strcmp(chip->valuestring, "esp32c3") != 0) {
                continue;
            }
            const cJSON *dir = cJSON_GetObjectItemCaseSensitive(t, "dir");
            const cJSON *files = cJSON_GetObjectItemCaseSensitive(t, "files");
            const cJSON *app = cJSON_IsObject(files) ?
                               cJSON_GetObjectItemCaseSensitive(files, "app") : NULL;
            const cJSON *hashes = cJSON_GetObjectItemCaseSensitive(t, "sha256");
            const cJSON *sh = cJSON_IsObject(hashes) ?
                              cJSON_GetObjectItemCaseSensitive(hashes, "app") : NULL;
            if (cJSON_IsString(dir) && cJSON_IsString(app) && cJSON_IsString(sh) &&
                hex_to_bytes(sh->valuestring, info->sha256, 32)) {
                snprintf(info->app_path, sizeof(info->app_path), "%s/%s",
                         dir->valuestring, app->valuestring);
                ok = true;
                break;
            }
        }
    }
    cJSON_Delete(root);
    return ok;
}

static esp_err_t send_frame(ota_gateway_t *gw, ota_hdr_t *hdr,
                            const uint8_t *plain, size_t len)
{
    uint8_t frame[OTA_MAX_FRAME];
    size_t flen = 0;
    hdr->magic = OTA_MAGIC;
    hdr->proto_ver = OTA_PROTOCOL_VERSION;
    hdr->flags = 1;
    hdr->seq = ++gw->tx_seq;
    hdr->len = (uint16_t)len;
    hdr->target_ids = OTA_ROLE_BIT(gw->target_id);
    hdr->status = 0;
    hdr->reserved = 0;

    esp_err_t err = ota_frame_seal(gw->key, NODE_HUB, hdr->seq, hdr, plain, len,
                                   frame, &flen);
    if (err != ESP_OK) return err;
    return gw->send(frame, flen, gw->send_ctx);
}

static uint32_t last_ack_seq(const ota_gateway_t *gw)
{
    xSemaphoreTake(gw->lock, portMAX_DELAY);
    uint32_t seq = gw->ack_seq;
    xSemaphoreGive(gw->lock);
    return seq;
}

/* Espera un ACK/NACK nuevo (seq mayor al visto antes de enviar). El seq del
 * nodo es independiente del del gateway, por lo que no se exige igualdad. */
static bool wait_ack(ota_gateway_t *gw, uint32_t seen, uint32_t *offset,
                     uint8_t *status)
{
    for (int i = 0; i < OTA_GW_ACK_TIMEOUT_MS / 20; i++) {
        xSemaphoreTake(gw->lock, portMAX_DELAY);
        bool got = gw->ack_seq > seen &&
                   (gw->ack_type == OTA_T_ACK || gw->ack_type == OTA_T_NACK);
        if (got) {
            *offset = gw->ack_offset;
            *status = gw->ack_status;
        }
        xSemaphoreGive(gw->lock);
        if (got) return true;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return false;
}

static esp_err_t send_meta(ota_gateway_t *gw, uint8_t type, const ota_meta_t *meta,
                           uint32_t *ack_offset)
{
    uint8_t raw[OTA_META_LEN];
    ota_meta_encode(meta, raw);
    for (int attempt = 0; attempt < OTA_GW_MAX_RETRIES; attempt++) {
        ota_hdr_t hdr;
        memset(&hdr, 0, sizeof(hdr));
        hdr.type = type;
        /* session_id = SHA256(sha256||fw_version): sin esto el receptor
         * compara su hash esperado contra ceros y rechaza con BAD_SESSION. */
        ota_session_from_meta(meta->sha256, meta->fw_version, hdr.session_id);
        hdr.offset = (type == OTA_T_END) ? meta->total_len : 0;
        uint32_t crc = 0;
        ota_crc32(raw, sizeof(raw), &crc);
        hdr.crc32 = crc;
        uint32_t seen = last_ack_seq(gw);
        if (send_frame(gw, &hdr, raw, sizeof(raw)) != ESP_OK) {
            return ESP_FAIL;
        }
        uint32_t off = 0;
        uint8_t status = OTA_ST_OK;
        if (wait_ack(gw, seen, &off, &status) && status == OTA_ST_OK) {
            *ack_offset = off;
            return ESP_OK;
        }
        if (type == OTA_T_END && status == OTA_ST_BAD_SESSION) {
            /* Con todo el app.bin ya ACKed, un END que llega a un nodo
             * SIN sesion solo puede significar que commitio y reinicio.
             * NO es confirmacion comprobada: el caller debe verificar
             * vida real (el nodo respondiendo su siguiente hola) antes
             * de declarar la transferencia terminada. */
            ESP_LOGW(TAG, "END: el nodo reinicio tras commit (ACK final perdido)");
            *ack_offset = 0;
            return ESP_ERR_INVALID_STATE;
        }
        ESP_LOGW(TAG, "%s reintento %d (status=%u off=%u)",
                 type == OTA_T_BEGIN ? "BEGIN" : "END", attempt + 1,
                 status, (unsigned)off);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    return ESP_ERR_TIMEOUT;
}

esp_err_t ota_gateway_start(ota_gateway_t *gw, const char *base_url)
{
    if (gw == NULL || gw->busy || base_url == NULL || gw->key == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(gw->lock, portMAX_DELAY);
    if (gw->busy) {
        xSemaphoreGive(gw->lock);
        return ESP_ERR_INVALID_STATE;
    }
    gw->busy = true;
    xSemaphoreGive(gw->lock);
    esp_err_t result = ESP_FAIL;
    esp_http_client_handle_t http = NULL;
    char *manifest_text = malloc(MANIFEST_MAX);
    if (manifest_text == NULL) {
        gw->busy = false;
        return ESP_ERR_NO_MEM;
    }

    char url[OTA_GW_URL_LEN];
    snprintf(url, sizeof(url), "%s/manifest.json", base_url);
    if (http_get_init(&http, url) != ESP_OK) goto done;
    int mlen = read_some(http, (uint8_t *)manifest_text, MANIFEST_MAX - 1);
    esp_http_client_cleanup(http);
    http = NULL;
    if (mlen <= 0) goto done;
    manifest_text[mlen] = '\0';

    ota_manifest_info_t info;
    memset(&info, 0, sizeof(info));
    if (!parse_manifest(manifest_text, &info)) {
        ESP_LOGE(TAG, "manifest.json sin target esp32c3 o sha256 invalido");
        goto done;
    }

    snprintf(url, sizeof(url), "%s/%s", base_url, info.app_path);
    if (http_get_init(&http, url) != ESP_OK) goto done;
    int64_t total = esp_http_client_get_content_length(http);
    if (total <= 0 || total > OTA_MAX_APP_BYTES) {
        ESP_LOGE(TAG, "Content-Length invalido: %lld", (long long)total);
        goto done;
    }

    ota_meta_t meta;
    memset(&meta, 0, sizeof(meta));
    meta.total_len = (uint32_t)total;
    memcpy(meta.sha256, info.sha256, 32);
    memcpy(meta.fw_version, info.version, OTA_VERSION_LEN);

    uint32_t ack_off = 0;
    if (gw->progress != NULL) gw->progress(0, "begin", gw->progress_ctx);
    result = send_meta(gw, OTA_T_BEGIN, &meta, &ack_off);
    if (result != ESP_OK) goto done;
    if (ack_off > meta.total_len) {
        result = ESP_ERR_INVALID_RESPONSE;
        goto done;
    }

    /* Si el nodo tenia mas bytes confirmados que el stream HTTP, reposicionar. */
    if (ack_off > 0) {
        esp_http_client_cleanup(http);
        http = NULL;
        if (http_get_init(&http, url) != ESP_OK) goto done;
        uint8_t scratch[256];
        uint32_t left = ack_off;
        while (left > 0) {
            int n = read_some(http, scratch,
                              left < sizeof(scratch) ? left : sizeof(scratch));
            if (n <= 0) {
                result = ESP_ERR_INVALID_RESPONSE;
                goto done;
            }
            left -= (uint32_t)n;
        }
    }

    uint32_t offset = ack_off;
    while (offset < meta.total_len) {
        uint8_t plain[OTA_CHUNK_PAYLOAD];
        size_t want = meta.total_len - offset;
        if (want > OTA_CHUNK_PAYLOAD) want = OTA_CHUNK_PAYLOAD;
        int got = read_some(http, plain, want);
        if (got != (int)want) {
            ESP_LOGE(TAG, "HTTP corto en offset=%u (got=%d want=%u)",
                     (unsigned)offset, got, (unsigned)want);
            result = ESP_ERR_INVALID_RESPONSE;
            goto done;
        }

        bool acked = false;
        bool rewinded = false;
        /* La sesion se calcula una vez y viaja en cada CHUNK: el receptor
         * compara contra su sesion guardada y rechaza ceros. */
        uint8_t session[OTA_SESSION_LEN];
        ota_session_from_meta(meta.sha256, meta.fw_version, session);
        for (int attempt = 0; attempt < OTA_GW_MAX_RETRIES && !acked && !rewinded; attempt++) {
            ota_hdr_t hdr;
            memset(&hdr, 0, sizeof(hdr));
            hdr.type = OTA_T_CHUNK;
            memcpy(hdr.session_id, session, OTA_SESSION_LEN);
            hdr.offset = offset;
            uint32_t seen = last_ack_seq(gw);
            if (send_frame(gw, &hdr, plain, want) != ESP_OK) {
                result = ESP_FAIL;
                goto done;
            }
            uint32_t rep = 0;
            uint8_t status = OTA_ST_OK;
            if (!wait_ack(gw, seen, &rep, &status)) {
                ESP_LOGW(TAG, "ACK timeout en offset=%u, reintento %d",
                         (unsigned)offset, attempt + 1);
                continue;
            }
            if (status == OTA_ST_OK &&
                (rep == offset + want || rep >= meta.total_len)) {
                offset = rep;
                acked = true;
            } else if (status == OTA_ST_BAD_OFFSET && rep < offset) {
                /* El nodo pidio reanudar desde atras: reposicionar HTTP. */
                ESP_LOGW(TAG, "reanudacion pedida desde offset=%u (era %u)",
                         (unsigned)rep, (unsigned)offset);
                esp_http_client_cleanup(http);
                http = NULL;
                if (http_get_init(&http, url) != ESP_OK) {
                    result = ESP_FAIL;
                    goto done;
                }
                uint8_t scratch[256];
                uint32_t left = rep;
                while (left > 0) {
                    int n = read_some(http, scratch,
                                      left < sizeof(scratch) ? left : sizeof(scratch));
                    if (n <= 0) {
                        result = ESP_ERR_INVALID_RESPONSE;
                        goto done;
                    }
                    left -= (uint32_t)n;
                }
                offset = rep;
                rewinded = true;   /* recalcular siguiente chunk desde el stream */
                break;
            } else {
                ESP_LOGW(TAG, "NACK status=%u offset=%u (enviado %u)",
                         status, (unsigned)rep, (unsigned)offset);
                vTaskDelay(pdMS_TO_TICKS(50));
            }
        }
        if (rewinded) {
            continue;
        }
        if (!acked) {
            result = ESP_ERR_TIMEOUT;
            goto done;
        }
        if (gw->progress != NULL) {
            int pct = (int)(((uint64_t)offset * 100) / meta.total_len);
            if (pct > 100) pct = 100;
            gw->progress(pct, "chunk", gw->progress_ctx);
        }
        vTaskDelay(pdMS_TO_TICKS(OTA_GW_CHUNK_DELAY_MS));
    }

    uint32_t end_off = 0;
    result = send_meta(gw, OTA_T_END, &meta, &end_off);
    if (result == ESP_OK) {
        ESP_LOGI(TAG, "OTA END confirmado (%u bytes)", (unsigned)meta.total_len);
        if (gw->progress != NULL) gw->progress(100, "done", gw->progress_ctx);
    }

done:
    if (http != NULL) esp_http_client_cleanup(http);
    free(manifest_text);
    xSemaphoreTake(gw->lock, portMAX_DELAY);
    gw->busy = false;
    xSemaphoreGive(gw->lock);
    return result;
}
