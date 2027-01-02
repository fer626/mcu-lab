/*
 * app - ESP-NOW "hello/mundo" demo con mensajes AUTENTICADOS y CIFRADOS
 *
 * Capa unica (app): AES-128-GCM (mbedTLS 3.x) con AAD sobre la cabecera, seq y
 *                   anti-replay. Cada clave se deriva de una unica raiz opaca
 *                   (DEVICE_SEED) y la MAC del dispositivo, asi que no hay
 *                   tablas de roles ni MACs fijas en la configuracion.
 *
 * ESP32-S3 (hub)  : envia "hola" por ESP-NOW y muestra en el OLED el nombre y
 *                   mensaje de cada nodo que responde. Solo muestra mensajes
 *                   cuyo tag GCM es valido y cuyo seq es nuevo.
 * ESP32-C3 (nodo) : responde "<recibido> mundo" cifrado con su clave derivada.
 *                   El nombre por defecto es c3-XXXX y se cambia con `name`.
 */
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_chip_info.h"
#include "esp_app_desc.h"
#include "esp_console.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "board.h"
#include "crypto.h"
#include "device_key.h"
#include "ota_crypto.h"
#include "ota_gateway.h"
#include "ota_receiver.h"
#include "protocol.h"
#include "protocol_ota.h"
#include "ssd1306.h"
#include "wifi_store.h"

#if __has_include("secrets.h")
#include "secrets.h"
#define USING_DEV_KEYS 0
#else
#include "secrets_dev.h"
#define USING_DEV_KEYS 1
#endif

#define RX_QUEUE_LEN   16   /* holgura para streaming OTA por ESP-NOW */
#define NEKO_NAME_LEN  24

#define MSG_HELLO      1
#define MSG_REPLY      2

static const char *TAG = "app";

static bool is_ota_rx_type(uint8_t t)
{
    return t == OTA_T_BEGIN || t == OTA_T_CHUNK || t == OTA_T_END ||
           t == OTA_T_ACK || t == OTA_T_NACK || t == OTA_T_STATUS;
}

typedef struct {
    uint8_t src[6];
    int len;
    uint8_t data[ESP_NOW_MAX_DATA_LEN];
} rx_packet_t;

static QueueHandle_t s_rx_queue;

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (dst_size == 0) {
        return;
    }
    size_t n = strlen(src);
    if (n >= dst_size) {
        n = dst_size - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void nvs_init(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
}

static void log_boot_info(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    ESP_LOGI(TAG, "==============================================");
    ESP_LOGI(TAG, "  boot");
#if CONFIG_IDF_TARGET_ESP32S3
    ESP_LOGI(TAG, "  role        : hub (ESP32-S3)");
#elif CONFIG_IDF_TARGET_ESP32C3
    ESP_LOGI(TAG, "  role        : node (ESP32-C3)");
#endif
    ESP_LOGI(TAG, "  target      : %s", CONFIG_IDF_TARGET);
    ESP_LOGI(TAG, "  cores       : %d", chip.cores);
    ESP_LOGI(TAG, "  revision    : %d", chip.revision);
    ESP_LOGI(TAG, "  MAC (STA)   : " MACSTR, MAC2STR(mac));
    ESP_LOGI(TAG, "  idf         : %s", esp_get_idf_version());
    ESP_LOGI(TAG, "  free heap   : %u bytes", (unsigned)esp_get_free_heap_size());
    ESP_LOGI(TAG, "  crypto      : AES-128-GCM + AAD + seq (mbedTLS)");
#if USING_DEV_KEYS
    ESP_LOGW(TAG, "  KEYS        : DEV (inseguras) - configura DEVICE_SEED");
#else
    ESP_LOGI(TAG, "  KEYS        : derivadas de DEVICE_SEED");
#endif
#if CONFIG_IDF_TARGET_ESP32S3
    ESP_LOGI(TAG, "  oled        : SSD1306 %dx%d @0x%02X (SDA=GPIO%d, SCL=GPIO%d)",
             OLED_WIDTH, OLED_HEIGHT, OLED_I2C_ADDR, OLED_SDA_GPIO, OLED_SCL_GPIO);
    ESP_LOGI(TAG, "  period      : %d ms", SEND_PERIOD_MS);
#elif CONFIG_IDF_TARGET_ESP32C3
    ESP_LOGI(TAG, "  tx power    : %d (%.2f dBm)", TX_POWER_QDBM, TX_POWER_QDBM * 0.25);
#endif
    ESP_LOGI(TAG, "==============================================");
}

#if CONFIG_IDF_TARGET_ESP32S3
/* Forward declarations: los handlers se registran DENTRO de wifi_init,
 * antes de esp_wifi_start(), porque WIFI_EVENT_STA_START se despacha al
 * arrancar el radio y un registro tardio pierde el autoconnect. */
static void hub_wifi_event(void *arg, esp_event_base_t base, int32_t id,
                           void *event_data);
static void hub_ip_event(void *arg, esp_event_base_t base, int32_t id,
                         void *event_data);
#endif

static void wifi_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

#if CONFIG_IDF_TARGET_ESP32S3
    /* Sin interfaz STA no hay DHCP ni IP_EVENT_STA_GOT_IP: el gateway
     * HTTP LAN la necesita (los nodos C3 no requieren netif). */
    esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                                               &hub_wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               &hub_ip_event, NULL));
#endif

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    /* Consola legible: los I-level del driver inundan; lo nuestro
     * (app/ota_gw/ota_rx) es lo que importa ver. */
    esp_log_level_set("wifi", ESP_LOG_WARN);
    esp_log_level_set("net80211", ESP_LOG_WARN);
    /* ESP-NOW needs the radio listening, so keep power save off. */
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_max_tx_power(TX_POWER_QDBM));
}

/* Compartida por hub y nodo (p. ej. OTA_STATUS de rollback). */
static const uint8_t s_broadcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

#if CONFIG_IDF_TARGET_ESP32S3
static volatile bool s_sta_got_ip = false;
#endif

/* Identidad compacta bajo demanda: el banner de arranque se ahoga entre
 * los logs del driver Wi-Fi; `ver` responde en cualquier momento. */
static int cmd_ver(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const esp_app_desc_t *app = esp_ota_get_app_description();
    const esp_partition_t *run = esp_ota_get_running_partition();

    printf("=== ver ===\n");
#if CONFIG_IDF_TARGET_ESP32S3
    printf("role    : hub (ESP32-S3)\n");
#else
    printf("role    : node (ESP32-C3)\n");
#endif
    printf("firmware: %s\n", app->version);
    printf("slot    : %s @ 0x%06x\n", run->label, (unsigned)run->address);
#if CONFIG_IDF_TARGET_ESP32S3
    if (s_sta_got_ip) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            printf("wifi    : OK ch%u rssi %d\n", (unsigned)ap.primary, (int)ap.rssi);
        } else {
            uint8_t ch = 0;
            wifi_second_chan_t sec = WIFI_SECOND_CHAN_NONE;
            esp_wifi_get_channel(&ch, &sec);
            printf("wifi    : OK ch%u\n", (unsigned)ch);
        }
    } else {
        printf("wifi    : %s\n",
               wifi_store_present() ? ".. (reintentando)" : "-- (sin credenciales)");
    }
#endif
    printf("============\n");
    return 0;
}

#if CONFIG_IDF_TARGET_ESP32S3
/* ------------------------------- hub ------------------------------------ */

#define MAX_NODES     8
/* Nodos visibles: fila 0 = barra de estado Wi-Fi; debajo caben 3 nodos
 * de 3 roles (tinaco, bomba, cisterna). Reintento de panel caido/enchufado. */
#define VISIBLE_NODES 3
#define OLED_RETRY_PERIOD_MS 10000
/* Latido Wi-Fi: si hay credenciales pero no IP (AP fijado muerto, router
 * reiniciado, malla reorganizada), re-escanear y reintentar de forma
 * periodica e independiente del evento DISCONNECTED. */
#define WIFI_HEARTBEAT_PERIOD_MS 30000
/* Evidencia de vida tras un END con ACK final perdido: el nodo debe
 * responder su siguiente hola autenticado dentro de este plazo. */
#define OTA_LIVENESS_TIMEOUT_MS 40000

typedef struct {
    bool     used;
    uint8_t  mac[6];
    uint8_t  device_id;
    char     name[NEKO_NAME_LEN];
    char     text[NEKO_TEXT_LEN];
    int64_t  last_seen_us;
} node_entry_t;

static node_entry_t s_nodes[MAX_NODES];
static uint32_t s_last_seq[NODE_COUNT];
static bool s_oled_ok;
static ota_gateway_t s_ota_gw;
static uint8_t s_ota_target_key[16];
static int s_ota_last_pct = -1;

/* Barritas estilo GSM segun RSSI: 3 = excelente (>= -55), 2 = estable
 * (>= -70), 1 = mala pero conectada (>= -80), 0 = nula o sin IP.
 * Los detalles (canal, rssi exacto) siguen disponibles en `ver`. */
static int hub_wifi_bars(void)
{
    if (!s_sta_got_ip) {
        return 0;
    }
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return 0;
    }
    if (ap.rssi >= -55) return 3;
    if (ap.rssi >= -70) return 2;
    if (ap.rssi >= -80) return 1;
    return 0;
}

static void hub_render(void);

static void hub_send_cb(const esp_now_send_info_t *tx_info, esp_now_send_status_t status)
{
    (void)tx_info;
    ESP_LOGD(TAG, "TX -> broadcast: %s",
             status == ESP_NOW_SEND_SUCCESS ? "ok" : "failed");
}

static void hub_recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    rx_packet_t pkt = { 0 };
    memcpy(pkt.src, info->src_addr, sizeof(pkt.src));
    pkt.len = len < ESP_NOW_MAX_DATA_LEN ? len : ESP_NOW_MAX_DATA_LEN;
    memcpy(pkt.data, data, pkt.len);

    if (xQueueSend(s_rx_queue, &pkt, 0) != pdTRUE) {
        ESP_LOGW(TAG, "RX queue full, dropping packet");
    }
}

static node_entry_t *hub_find_or_add(const uint8_t mac[6])
{
    node_entry_t *free_slot = NULL;

    for (int i = 0; i < MAX_NODES; i++) {
        if (s_nodes[i].used && memcmp(s_nodes[i].mac, mac, 6) == 0) {
            return &s_nodes[i];
        }
        if (!s_nodes[i].used && free_slot == NULL) {
            free_slot = &s_nodes[i];
        }
    }

    if (free_slot != NULL) {
        free_slot->used = true;
        memcpy(free_slot->mac, mac, 6);
    }
    return free_slot;
}

static void hub_progress(int percent, const char *stage, void *ctx)
{
    (void)ctx;
    if (strcmp(stage, "chunk") == 0 && percent == s_ota_last_pct) {
        return;   /* no saturar el I2C: solo redibujar al cambiar el % */
    }
    s_ota_last_pct = percent;
    if (s_oled_ok) {
        if (ssd1306_progress(percent, stage) != ESP_OK) {
            s_oled_ok = false;
        }
    }
    if (strcmp(stage, "done") == 0 || strcmp(stage, "rollback") == 0) {
        vTaskDelay(pdMS_TO_TICKS(1500));
        s_ota_last_pct = -1;
        hub_render();
    }
}

static esp_err_t hub_ota_send(const uint8_t *frame, size_t len, void *ctx)
{
    (void)ctx;
    /* Se difunde por broadcast; cada trama va sellada con la clave derivada
     * de la MAC del destino, asi que solo ese nodo puede abrirla. */
    return esp_now_send(s_broadcast, frame, len);
}

static void hub_handle_rx(const rx_packet_t *pkt)
{
    if (pkt->len >= OTA_HDR_LEN && pkt->data[0] == OTA_MAGIC &&
        is_ota_rx_type(pkt->data[1])) {
        ota_gateway_on_frame(&s_ota_gw, pkt->data, (size_t)pkt->len);
        return;
    }

    secure_msg_t m;
    if (pkt->len != (int)sizeof(m)) {
        ESP_LOGW(TAG, "RX <- " MACSTR ": bad length %d (want %u)",
                 MAC2STR(pkt->src), pkt->len, (unsigned)sizeof(m));
        return;
    }
    memcpy(&m, pkt->data, sizeof(m));

    if (m.magic != 'N' || m.type != MSG_REPLY || m.dst != NODE_HUB) {
        ESP_LOGW(TAG, "RX <- " MACSTR ": bad header (magic=0x%02X type=%u dst=%u)",
                 MAC2STR(pkt->src), m.magic, m.type, m.dst);
        return;
    }
    if (m.src == NODE_HUB || m.src >= NODE_COUNT) {
        ESP_LOGW(TAG, "RX <- " MACSTR ": bad src %u", MAC2STR(pkt->src), m.src);
        return;
    }

    uint8_t key[16];
    device_key_derive(DEVICE_SEED, pkt->src, key);

    /* Anti-replay: se descarta cualquier seq ya visto para ese nodo. */
    if (m.seq <= s_last_seq[m.src]) {
        ESP_LOGW(TAG, "RX <- " MACSTR ": replay seq=%u (last=%u)",
                 MAC2STR(pkt->src), (unsigned)m.seq, (unsigned)s_last_seq[m.src]);
        return;
    }

    plain_t plain;
    size_t plain_len = 0;
    if (crypto_open(key, &m, &plain, &plain_len) != ESP_OK) {
        ESP_LOGW(TAG, "RX <- " MACSTR ": AUTH FAILED src=%u seq=%u (descartado)",
                 MAC2STR(pkt->src), m.src, (unsigned)m.seq);
        return;   /* tag invalido: no se muestra en el OLED */
    }

    s_last_seq[m.src] = m.seq;

    node_entry_t *e = hub_find_or_add(pkt->src);
    if (e == NULL) {
        ESP_LOGW(TAG, "node table full, ignoring " MACSTR, MAC2STR(pkt->src));
        return;
    }

    plain.name[NEKO_NAME_LEN - 1] = '\0';
    plain.text[NEKO_TEXT_LEN - 1] = '\0';
    copy_str(e->name, sizeof(e->name), plain.name);
    copy_str(e->text, sizeof(e->text), plain.text);
    e->device_id = m.src;
    e->last_seen_us = esp_timer_get_time();

    ESP_LOGI(TAG, "AUTH OK <- %s (" MACSTR ") seq=%u: \"%s\"",
             e->name, MAC2STR(pkt->src), (unsigned)m.seq, e->text);

    if (!ota_gateway_busy(&s_ota_gw)) {
        hub_render();
    }
}

static void hub_render(void)
{
    if (!s_oled_ok) {
        return;
    }

    /* Sort node indices by most-recently seen first (insertion sort). */
    int order[MAX_NODES];
    int count = 0;
    for (int i = 0; i < MAX_NODES; i++) {
        if (s_nodes[i].used) {
            order[count++] = i;
        }
    }
    for (int i = 1; i < count; i++) {
        int key = order[i];
        int j = i - 1;
        while (j >= 0 && s_nodes[order[j]].last_seen_us < s_nodes[key].last_seen_us) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = key;
    }

    ssd1306_clear();
    ssd1306_draw_signal_bars(OLED_WIDTH - 11, 0, hub_wifi_bars());
    if (count == 0) {
        ssd1306_draw_text(0, 8, "ESP-NOW hub");
        ssd1306_draw_text(0, 24, "esperando nodos...");
    } else {
        for (int i = 0; i < count && i < VISIBLE_NODES; i++) {
            node_entry_t *e = &s_nodes[order[i]];
            ssd1306_draw_text(0, 8 + i * 16, e->name);
            ssd1306_draw_text(0, 8 + i * 16 + 8, e->text);
        }
    }
    if (ssd1306_flush() != ESP_OK) {
        /* El panel no contesta (rail cortado, cable fuera): se marca
         * caida para que hub_task reintente init sin reiniciar el chip. */
        s_oled_ok = false;
        ESP_LOGW(TAG, "OLED sin respuesta; reintentos cada %d ms",
                 OLED_RETRY_PERIOD_MS);
    }
}

static void hub_broadcast(const char *msg)
{
    /* El "hola" es publico: solo dispara la respuesta cifrada del nodo. */
    esp_err_t err = esp_now_send(s_broadcast, (const uint8_t *)msg, strlen(msg) + 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "send failed: %s", esp_err_to_name(err));
    }
}

static int cmd_ota_hub(int argc, char **argv)
{
    if (argc < 2) {
        printf("uso: ota http://<IP_LAN>:18080 [tinaco|bomba|cisterna]\n");
        return 1;
    }
    if (strncmp(argv[1], "http://", 7) != 0) {
        printf("ota: solo se permite http:// en LAN\n");
        return 1;
    }
    uint8_t target = NODE_TINACO;
    if (argc >= 3) {
        if (strcmp(argv[2], "tinaco") == 0)       target = NODE_TINACO;
        else if (strcmp(argv[2], "bomba") == 0)   target = NODE_BOMBA;
        else if (strcmp(argv[2], "cisterna") == 0) target = NODE_CISTERNA;
        else { printf("ota: rol desconocido %s\n", argv[2]); return 1; }
    }
    /* La clave del destino se deriva de su MAC, aprendida de su ultima
     * respuesta autenticada (no hay MACs fijas en la configuracion). */
    const node_entry_t *dst = NULL;
    for (int i = 0; i < MAX_NODES; i++) {
        if (s_nodes[i].used && s_nodes[i].device_id == target) {
            dst = &s_nodes[i];
            break;
        }
    }
    if (dst == NULL) {
        printf("ota: aun no hay respuesta autenticada del nodo %u; espera al trigger\n",
               (unsigned)target);
        return 1;
    }
    device_key_derive(DEVICE_SEED, dst->mac, s_ota_target_key);
    ota_gateway_set_target(&s_ota_gw, target, s_ota_target_key);
    int64_t before_us = esp_timer_get_time();
    esp_err_t rc = ota_gateway_start(&s_ota_gw, argv[1]);
    if (rc == ESP_ERR_INVALID_STATE) {
        /* END con ACK final perdido: el nodo reinicio tras commit.
         * Exito solo con evidencia: que responda su siguiente hola. */
        int64_t deadline_us = before_us + (int64_t)OTA_LIVENESS_TIMEOUT_MS * 1000;
        while (esp_timer_get_time() < deadline_us) {
            if (dst->last_seen_us > before_us) {
                printf("ota: transferencia confirmada (nodo reinicio y ya responde)\n");
                return 0;
            }
            vTaskDelay(pdMS_TO_TICKS(500));
        }
        printf("ota: commit asumido pero el nodo no responde tras reiniciar; revisalo\n");
        return 1;
    }
    if (rc != ESP_OK) {
        printf("ota: transferencia fallida (revisa logs)\n");
        return 1;
    }
    printf("ota: transferencia confirmada\n");
    return 0;
}

/* ------------------- Wi-Fi STA del hub (HTTP LAN) ----------------------- */

#define WIFI_JOIN_TIMEOUT_MS 15000

static void hub_wifi_apply(const wifi_credentials_t *cred);

/* Escanea y fija en NVS el BSSID del AP del SSID que este en el canal
 * ESP-NOW: las mallas con nodos en canales distintos rompen el enlace
 * con los C3 si el hub vaga entre ellos. */
static void hub_wifi_pick_bssid(wifi_credentials_t *cred);

static int cmd_wifi_hub(int argc, char **argv)
{
    if (argc == 1) {
        if (!wifi_store_present()) {
            printf("wifi: sin credenciales (usa: wifi <ssid> <password>)\n");
            return 0;
        }
        uint8_t ch = 0;
        wifi_second_chan_t sec = WIFI_SECOND_CHAN_NONE;
        esp_wifi_get_channel(&ch, &sec);
        printf("wifi: credenciales en NVS | %s | canal %u\n",
               s_sta_got_ip ? "con IP" : "sin IP", (unsigned)ch);
        return 0;
    }

    if (strcmp(argv[1], "clear") == 0) {
        esp_wifi_disconnect();
        wifi_store_clear();
        printf("wifi: credenciales borradas\n");
        return 0;
    }

    if (argc < 3) {
        printf("uso: wifi <ssid> <password> | clear\n");
        return 1;
    }
    if (wifi_store_save(argv[1], argv[2]) != ESP_OK) {
        printf("wifi: credenciales invalidas (ssid 1..32, password 1..64, sin espacios)\n");
        return 1;
    }

    wifi_credentials_t cred;
    if (wifi_store_load(&cred) != ESP_OK) {
        printf("wifi: error leyendo NVS\n");
        return 1;
    }
    hub_wifi_pick_bssid(&cred);
    hub_wifi_apply(&cred);

    s_sta_got_ip = false;
    esp_err_t err = esp_wifi_disconnect();
    if (err == ESP_OK || err == ESP_ERR_WIFI_NOT_STARTED) {
        err = esp_wifi_connect();
    }
    if (err != ESP_OK) {
        printf("wifi: connect fallo: %s\n", esp_err_to_name(err));
        return 1;
    }

    const int step_ms = 250;
    for (int waited = 0; waited < WIFI_JOIN_TIMEOUT_MS && !s_sta_got_ip;
         waited += step_ms) {
        vTaskDelay(pdMS_TO_TICKS(step_ms));
    }
    if (!s_sta_got_ip) {
        printf("wifi: sin IP tras %d ms (revisa credenciales); sigo reintentando\n",
               WIFI_JOIN_TIMEOUT_MS);
        return 1;
    }

    uint8_t ch = 0;
    wifi_second_chan_t sec = WIFI_SECOND_CHAN_NONE;
    if (esp_wifi_get_channel(&ch, &sec) == ESP_OK) {
        if (ch != ESPNOW_CHANNEL) {
            printf("wifi: ATENCION: el AP esta en canal %u y ESP-NOW usa %d\n",
                   (unsigned)ch, ESPNOW_CHANNEL);
        } else {
            printf("wifi: conectado en canal %u (== ESP-NOW)\n", (unsigned)ch);
        }
    }
    return 0;
}

static void hub_wifi_apply(const wifi_credentials_t *cred)
{
    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, cred->ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, cred->pass, sizeof(cfg.sta.password));
    /* WPA2: los AP de despliegue suelen ser WPA2/WPA3 en transicion. */
    cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    bool pin = false;
    for (int i = 0; i < 6; i++) {
        if (cred->bssid[i] != 0xFF) {
            pin = true;
            break;
        }
    }
    if (pin) {
        cfg.sta.bssid_set = true;
        memcpy(cfg.sta.bssid, cred->bssid, 6);
    }
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
}

static void hub_wifi_pick_bssid(wifi_credentials_t *cred)
{
    /* El pin aplica en esta misma conexion: la copia en memoria se
     * actualiza junto con la NVS. */
    memset(cred->bssid, 0xFF, sizeof(cred->bssid));

    wifi_scan_config_t scan_cfg = {
        .ssid = (uint8_t *)cred->ssid,
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };
    if (esp_wifi_scan_start(&scan_cfg, true) != ESP_OK) {
        ESP_LOGW(TAG, "STA: escaneo fallido; conectando sin BSSID fijo");
        (void)wifi_store_save_bssid(NULL);
        return;
    }

    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    if (n == 0) {
        ESP_LOGW(TAG, "STA: el SSID no aparece en el escaneo");
        (void)wifi_store_save_bssid(NULL);
        return;
    }

    wifi_ap_record_t *recs = malloc(n * sizeof(*recs));
    if (recs == NULL) {
        (void)wifi_store_save_bssid(NULL);
        return;
    }
    esp_wifi_scan_get_ap_records(&n, recs);

    const wifi_ap_record_t *pick = NULL;
    for (int i = 0; i < n; i++) {
        if (strcmp((const char *)recs[i].ssid, cred->ssid) != 0) {
            continue;
        }
        if (recs[i].primary == ESPNOW_CHANNEL) {
            pick = &recs[i];
            break;
        }
        if (pick == NULL) {
            pick = &recs[i];   /* respaldo: primer AP del SSID */
        }
    }
    if (pick != NULL) {
        memcpy(cred->bssid, pick->bssid, 6);
        (void)wifi_store_save_bssid(pick->bssid);
        if (pick->primary == ESPNOW_CHANNEL) {
            ESP_LOGI(TAG, "STA: AP fijado en canal %d (== ESP-NOW)",
                     (int)pick->primary);
        } else {
            ESP_LOGW(TAG, "STA: AVISO ningun AP del SSID en canal %d; fijando canal %d (ESP-NOW se rompe)",
                     ESPNOW_CHANNEL, (int)pick->primary);
        }
    } else {
        (void)wifi_store_save_bssid(NULL);
    }
    free(recs);
}

static void hub_wifi_event(void *arg, esp_event_base_t base, int32_t id,
                           void *event_data)
{
    (void)arg;
    (void)base;
    (void)event_data;
    wifi_credentials_t cred;

    /* Sin rama WIFI_EVENT_STA_START: ese evento se despacha mientras
     * app_main aun inicializa ESP-NOW y llamar a la API wifi desde la
     * tarea de eventos corrompia el driver (boot loop). El connect
     * inicial se hace desde app_main, ya inicializado todo. */
    if (id == WIFI_EVENT_STA_DISCONNECTED) {
        s_sta_got_ip = false;
        if (wifi_store_load(&cred) == ESP_OK) {
            ESP_LOGW(TAG, "STA desconectado; reintentando");
            esp_wifi_connect();
        }
        if (!ota_gateway_busy(&s_ota_gw)) {
            hub_render();
        }
    }
}

static void hub_ip_event(void *arg, esp_event_base_t base, int32_t id,
                         void *event_data)
{
    (void)arg;
    (void)base;
    if (id != IP_EVENT_STA_GOT_IP) {
        return;
    }
    const ip_event_got_ip_t *evt = (const ip_event_got_ip_t *)event_data;
    (void)evt;
    s_sta_got_ip = true;
    uint8_t ch = 0;
    wifi_second_chan_t sec = WIFI_SECOND_CHAN_NONE;
    esp_wifi_get_channel(&ch, &sec);
    ESP_LOGI(TAG, "STA con IP (canal %u)", (unsigned)ch);
    if (ch != ESPNOW_CHANNEL) {
        ESP_LOGW(TAG, "canal del AP (%u) != canal ESP-NOW (%d): el enlace con los nodos se rompe",
                 (unsigned)ch, ESPNOW_CHANNEL);
    }
    if (!ota_gateway_busy(&s_ota_gw)) {
        hub_render();
    }
}


static void hub_repl_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "s3> ";
    repl_cfg.max_cmdline_length = 192;

#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    esp_console_dev_usb_serial_jtag_config_t dev_cfg =
        ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&dev_cfg, &repl_cfg, &repl));
#elif CONFIG_ESP_CONSOLE_USB_CDC
    esp_console_dev_usb_cdc_config_t dev_cfg = ESP_CONSOLE_DEV_CDC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_cdc(&dev_cfg, &repl_cfg, &repl));
#else
    esp_console_dev_uart_config_t dev_cfg = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_uart(&dev_cfg, &repl_cfg, &repl));
#endif

    const esp_console_cmd_t ver_cmd = {
        .command = "ver",
        .help = "Compact identity: firmware, running slot, wifi state",
        .func = &cmd_ver,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&ver_cmd));

    const esp_console_cmd_t ota_cmd = {
        .command = "ota",
        .help = "Push OTA from LAN HTTP server to a C3 node: ota <url> [role]",
        .hint = "<url> [tinaco|bomba|cisterna]",
        .func = &cmd_ota_hub,
    };
    const esp_console_cmd_t wifi_cmd = {
        .command = "wifi",
        .help = "Join the deployment LAN; credentials stay in local NVS: wifi <ssid> <password> | clear",
        .hint = "<ssid> <password> | clear",
        .func = &cmd_wifi_hub,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&ota_cmd));
    ESP_ERROR_CHECK(esp_console_cmd_register(&wifi_cmd));

    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

static void hub_task(void *arg)
{
    (void)arg;
    TickType_t last_send = xTaskGetTickCount() - pdMS_TO_TICKS(SEND_PERIOD_MS);
    TickType_t last_oled_try = 0;
    TickType_t last_wifi_try = 0;

    while (1) {
        rx_packet_t pkt;
        if (xQueueReceive(s_rx_queue, &pkt, pdMS_TO_TICKS(200)) == pdTRUE) {
            hub_handle_rx(&pkt);
        }

        TickType_t now = xTaskGetTickCount();
        if (now - last_send >= pdMS_TO_TICKS(SEND_PERIOD_MS)) {
            ESP_LOGI(TAG, "TX -> broadcast: \"hola\" (trigger, sin datos)");
            hub_broadcast("hola");
            last_send = now;
        }

        /* OLED robusta sin lecturas (el modo read I2C del SSD1306 es
         * OPCIONAL y este modulo no lo implementa): sondeo de presencia
         * + refresco periodico. Un panel reconectado a medias (display
         * apagado pero ACK) queda re-configurado en el mismo ciclo. */
        if (now - last_oled_try >= pdMS_TO_TICKS(OLED_RETRY_PERIOD_MS)) {
            last_oled_try = now;
            if (s_oled_ok) {
                if (!ssd1306_present()) {
                    s_oled_ok = false;
                    ESP_LOGW(TAG, "OLED ausente (sin ACK); re-init en curso");
                } else {
                    /* Latido invisible: reconfigura sin apagar el display
                     * y redibuja el mismo contenido; revives un panel
                     * muerto en silencio sin que el ojo lo note. */
                    (void)ssd1306_reconfigure();
                    hub_render();
                }
            }
            if (!s_oled_ok) {
                if (ssd1306_init() == ESP_OK) {
                    s_oled_ok = true;
                    ESP_LOGI(TAG, "OLED recuperada");
                    hub_render();
                }
            }
        }

        /* Wi-Fi robusta (misma leccion que la OLED): el reintento por
         * evento DISCONNECTED no basta si el AP fijado (BSSID) murio.
         * Re-escanear, re-elegir un AP vivo del SSID y reconectar. */
        if (wifi_store_present() && !s_sta_got_ip &&
            now - last_wifi_try >= pdMS_TO_TICKS(WIFI_HEARTBEAT_PERIOD_MS)) {
            last_wifi_try = now;
            wifi_credentials_t cred;
            if (wifi_store_load(&cred) == ESP_OK) {
                ESP_LOGW(TAG, "STA sin IP: re-escaneo y reintento");
                hub_wifi_pick_bssid(&cred);
                hub_wifi_apply(&cred);
                (void)esp_wifi_connect();
            }
        }
    }
}

#elif CONFIG_IDF_TARGET_ESP32C3
/* ------------------------------- node ----------------------------------- */

#define NODE_ROLE_ID NODE_TINACO   /* modo prueba: un solo C3 */

static char s_name[NEKO_NAME_LEN];
static char s_role[16] = "tinaco";
static uint8_t s_device_id = NODE_TINACO;
static uint8_t s_node_key[16];
static uint32_t s_seq;
static ota_receiver_t s_ota_rx;

static void node_name_from_mac(char *out, size_t n)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, n, "c3-%02X%02X", mac[4], mac[5]);
}

static void node_name_load(void)
{
    nvs_handle_t h;
    if (nvs_open("node", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_name);
        if (nvs_get_str(h, "name", s_name, &len) != ESP_OK || s_name[0] == '\0') {
            node_name_from_mac(s_name, sizeof(s_name));
        }
        len = sizeof(s_role);
        if (nvs_get_str(h, "role", s_role, &len) != ESP_OK || s_role[0] == '\0') {
            copy_str(s_role, sizeof(s_role), "tinaco");
        }
        uint32_t id = NODE_TINACO;
        if (nvs_get_u32(h, "device_id", &id) == ESP_OK && id < NODE_COUNT) {
            s_device_id = (uint8_t)id;
        }
        s_seq = 0;
        nvs_get_u32(h, "seq", &s_seq);
        nvs_close(h);
    } else {
        node_name_from_mac(s_name, sizeof(s_name));
        s_seq = 0;
    }

    ESP_LOGI(TAG, "node name: %s | id=%u role=%s | seq=%u",
             s_name, s_device_id, s_role, (unsigned)s_seq);
}

static void node_seq_save(void)
{
    nvs_handle_t h;
    if (nvs_open("node", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u32(h, "seq", s_seq);
        nvs_commit(h);
        nvs_close(h);
    }
}

static int cmd_name(int argc, char **argv)
{
    if (argc < 2) {
        printf("name: %s\n", s_name);
        return 0;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open("node", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        printf("nvs open failed: %s\n", esp_err_to_name(err));
        return 1;
    }

    if (strcmp(argv[1], "-") == 0 || strcmp(argv[1], "reset") == 0) {
        nvs_erase_key(h, "name");
        nvs_commit(h);
        nvs_close(h);
        node_name_from_mac(s_name, sizeof(s_name));
        printf("name reset to %s\n", s_name);
        return 0;
    }

    char buf[NEKO_NAME_LEN] = { 0 };
    size_t used = 0;
    for (int i = 1; i < argc; i++) {
        size_t l = strlen(argv[i]);
        size_t sep = (i > 1) ? 1 : 0;
        if (used + sep + l >= sizeof(buf)) {
            printf("name too long (max %d)\n", (int)sizeof(buf) - 1);
            nvs_close(h);
            return 1;
        }
        if (sep) {
            buf[used++] = ' ';
        }
        memcpy(buf + used, argv[i], l);
        used += l;
        buf[used] = '\0';
    }

    err = nvs_set_str(h, "name", buf);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        printf("save failed: %s\n", esp_err_to_name(err));
        return 1;
    }

    copy_str(s_name, sizeof(s_name), buf);
    printf("name set to %s\n", s_name);
    return 0;
}

/* Tras un rollback del bootloader, avisa al hub para que lo muestre en OLED. */
static void node_report_rollback(void)
{
    ota_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.type = OTA_T_STATUS;
    h.proto_ver = OTA_PROTOCOL_VERSION;
    h.flags = 1;
    h.seq = ++s_seq;
    h.target_ids = OTA_ROLE_BIT(NODE_HUB);
    h.status = OTA_ST_ROLLBACK;

    uint8_t frame[OTA_MAX_FRAME];
    size_t len = 0;
    if (ota_frame_seal(s_node_key, s_device_id, h.seq, &h, NULL, 0, frame, &len) == ESP_OK) {
        node_seq_save();
        esp_now_send(s_broadcast, frame, len);
        ESP_LOGW(TAG, "OTA_STATUS(ROLLBACK_DETECTED) enviado al hub");
    }
}

static int cmd_id(int argc, char **argv)
{
    (void)argc; (void)argv;
    printf("device_id=%u role=%s name=%s\n", s_device_id, s_role, s_name);
    return 0;
}

static void node_repl_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "c3> ";
    repl_cfg.max_cmdline_length = 96;

#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    esp_console_dev_usb_serial_jtag_config_t dev_cfg =
        ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&dev_cfg, &repl_cfg, &repl));
#elif CONFIG_ESP_CONSOLE_USB_CDC
    esp_console_dev_usb_cdc_config_t dev_cfg = ESP_CONSOLE_DEV_CDC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_cdc(&dev_cfg, &repl_cfg, &repl));
#elif CONFIG_ESP_CONSOLE_UART_DEFAULT || CONFIG_ESP_CONSOLE_UART_CUSTOM
    esp_console_dev_uart_config_t dev_cfg = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_uart(&dev_cfg, &repl_cfg, &repl));
#else
    ESP_LOGW(TAG, "no serial console; name stays at the MAC default");
    return;
#endif

    const esp_console_cmd_t ver_cmd = {
        .command = "ver",
        .help = "Compact identity: firmware, running slot",
        .func = &cmd_ver,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&ver_cmd));

    const esp_console_cmd_t name_cmd = {
        .command = "name",
        .help = "Show or set this node's name ('name -' resets to the MAC default)",
        .hint = "[text|-]",
        .func = &cmd_name,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&name_cmd));

    const esp_console_cmd_t id_cmd = {
        .command = "id",
        .help = "Show persisted device_id, role and name",
        .func = &cmd_id,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&id_cmd));
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

static void node_recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    rx_packet_t pkt = { 0 };
    memcpy(pkt.src, info->src_addr, sizeof(pkt.src));
    pkt.len = len < ESP_NOW_MAX_DATA_LEN ? len : ESP_NOW_MAX_DATA_LEN;
    memcpy(pkt.data, data, pkt.len);

    if (xQueueSend(s_rx_queue, &pkt, 0) != pdTRUE) {
        ESP_LOGW(TAG, "RX queue full, dropping packet");
    }
}

static bool node_add_peer(const uint8_t mac[6])
{
    if (esp_now_is_peer_exist(mac)) {
        return true;
    }
    esp_now_peer_info_t peer = { 0 };
    memcpy(peer.peer_addr, mac, sizeof(peer.peer_addr));
    peer.channel = ESPNOW_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;   /* el cifrado autenticado vive en la capa de aplicacion */

    esp_err_t err = esp_now_add_peer(&peer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not add peer " MACSTR ": %s",
                 MAC2STR(mac), esp_err_to_name(err));
        return false;
    }
    return true;
}

static void node_task(void *arg)
{
    (void)arg;
    rx_packet_t pkt;

    while (1) {
        if (xQueueReceive(s_rx_queue, &pkt, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        /* Tramas OTA v2 (cabecera 'N' + tipo >= 3): las decide protocol_ota.c. */
        if (pkt.len >= OTA_HDR_LEN && pkt.data[0] == OTA_MAGIC &&
            is_ota_rx_type(pkt.data[1])) {
            uint8_t ack[OTA_MAX_FRAME];
            size_t ack_len = 0;
            if (ota_receiver_handle(&s_ota_rx, pkt.data, (size_t)pkt.len,
                                    s_node_key, &s_seq, ack, &ack_len) == ESP_OK &&
                ack_len > 0 && node_add_peer(pkt.src)) {
                node_seq_save();
                esp_now_send(pkt.src, ack, ack_len);
                /* END committeado: el ACK ya salio por radio; dar tiempo
                 * a que la pila ESP-NOW lo transmita y reiniciar en la
                 * imagen nueva. */
                if (s_ota_rx.restart_pending) {
                    ESP_LOGW(TAG, "END confirmado; reiniciando en nueva imagen");
                    vTaskDelay(pdMS_TO_TICKS(500));
                    esp_restart();
                }
            }
            continue;
        }

        char text[ESP_NOW_MAX_DATA_LEN + 1];
        int n = pkt.len < ESP_NOW_MAX_DATA_LEN ? pkt.len : ESP_NOW_MAX_DATA_LEN;
        memcpy(text, pkt.data, n);
        text[n] = '\0';

        /* Solo respondemos al disparo publico del hub. */
        if (strcmp(text, "hola") != 0) {
            ESP_LOGD(TAG, "ignore non-hello frame (%d bytes)", pkt.len);
            continue;
        }
        if (!node_add_peer(pkt.src)) {
            continue;
        }

        plain_t plain;
        memset(&plain, 0, sizeof(plain));
        copy_str(plain.name, sizeof(plain.name), s_name);

        copy_str(plain.text, sizeof(plain.text), "Hola mundo, Neko");

        secure_msg_t reply;
        s_seq++;
        /* Se cifra la estructura completa (name + text + relleno), no solo la
         * longitud del texto: plain_t empieza por name[24], asi que un len
         * corto cifraba el prefijo del nombre y dejaba el mensaje fuera. */
        if (crypto_seal(s_node_key, s_device_id, s_seq, &plain, sizeof(plain), &reply) != ESP_OK) {
            ESP_LOGE(TAG, "crypto_seal failed");
            s_seq--;
            continue;
        }
        node_seq_save();

        ESP_LOGI(TAG, "TX -> " MACSTR ": %s: \"%s\" seq=%u (cifrado)",
                 MAC2STR(pkt.src), plain.name, plain.text, (unsigned)s_seq);

        esp_err_t err = esp_now_send(pkt.src, (const uint8_t *)&reply, sizeof(reply));
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "send failed: %s", esp_err_to_name(err));
        }
    }
}

#else
#error "This demo only defines roles for ESP32-S3 (hub) and ESP32-C3 (node)"
#endif

static void espnow_init(void)
{
    ESP_ERROR_CHECK(esp_now_init());

#if CONFIG_IDF_TARGET_ESP32S3
    esp_now_peer_info_t peer = { 0 };
    memcpy(peer.peer_addr, s_broadcast, sizeof(peer.peer_addr));
    peer.channel = ESPNOW_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));

    ESP_ERROR_CHECK(esp_now_register_send_cb(hub_send_cb));
    ESP_ERROR_CHECK(esp_now_register_recv_cb(hub_recv_cb));
#elif CONFIG_IDF_TARGET_ESP32C3
    ESP_ERROR_CHECK(esp_now_register_recv_cb(node_recv_cb));
#endif
}

void app_main(void)
{
    nvs_init();
    log_boot_info();

    wifi_init();

    s_rx_queue = xQueueCreate(RX_QUEUE_LEN, sizeof(rx_packet_t));
    configASSERT(s_rx_queue != NULL);

    espnow_init();

    ESP_LOGI(TAG, "ESP-NOW ready on channel %d", ESPNOW_CHANNEL);

#if CONFIG_IDF_TARGET_ESP32S3
    s_oled_ok = (ssd1306_init() == ESP_OK);
    if (!s_oled_ok) {
        ESP_LOGW(TAG, "OLED unavailable (check I2C wiring: SDA=GPIO%d, SCL=GPIO%d)",
                 OLED_SDA_GPIO, OLED_SCL_GPIO);
    }
    hub_render();
    ESP_ERROR_CHECK(ota_gateway_init(&s_ota_gw, NODE_TINACO,
                                     s_ota_target_key,
                                     hub_progress, NULL,
                                     hub_ota_send, NULL));
    xTaskCreate(hub_task, "hub", 4096, NULL, 5, NULL);

    /* Autoconnect con credenciales de NVS, ya con ESP-NOW y gateway
     * inicializados: llamar a la API wifi antes corrompia el driver
     * (el evento STA_START llega mientras esp_now_init aun corre). */
    {
        wifi_credentials_t cred;
        if (wifi_store_load(&cred) == ESP_OK) {
            ESP_LOGI(TAG, "STA: autoconnect con credenciales de NVS");
            hub_wifi_apply(&cred);
            (void)esp_wifi_connect();
        } else {
            ESP_LOGI(TAG, "STA sin credenciales: escribe wifi <ssid> <password>");
        }
    }

    hub_repl_start();
#elif CONFIG_IDF_TARGET_ESP32C3
    {
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        device_key_derive(DEVICE_SEED, mac, s_node_key);
    }
    node_name_load();
    ota_receiver_init(&s_ota_rx, s_device_id, s_role);
    ota_receiver_boot_check(&s_ota_rx);
    if (s_ota_rx.rollback_detected) {
        node_report_rollback();
    }
    xTaskCreate(node_task, "node", 4096, NULL, 5, NULL);
    node_repl_start();
#endif
}
