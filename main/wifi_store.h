/*
 * wifi_store.h - credenciales Wi-Fi del hub en NVS local.
 *
 * El hub S3 descarga manifest.json + app.bin por HTTP LAN, asi que debe
 * asociarse al AP 2.4 GHz del despliegue. El SSID y la password se
 * entregan por el REPL USB (o por el canal de control LAN futuro) y
 * viven SOLO en NVS: nunca en el repo publico ni en GitHub Secrets.
 * Ninguna funcion de este modulo loguea sus valores.
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"

/* Namespace y claves NVS propios (independientes de "node"). */
#define WIFI_STORE_NAMESPACE "wifi"
#define WIFI_STORE_MAX_SSID  32
#define WIFI_STORE_MAX_PASS  64

typedef struct {
    char ssid[WIFI_STORE_MAX_SSID + 1];
    char pass[WIFI_STORE_MAX_PASS + 1];
    /* BSSID del AP elegido (0xFF... = sin fijar). Se guarda para que el
     * hub no vague entre varios AP del mismo SSID (malla con nodos en
     * canales distintos romperia el canal ESP-NOW). */
    uint8_t bssid[6];
} wifi_credentials_t;

/* Guarda ssid/password; rechaza (sin truncar) cadenas vacias o demasiado
 * largas: ESP_ERR_INVALID_SIZE. */
esp_err_t wifi_store_save(const char *ssid, const char *pass);

/* Fija el BSSID del AP a usar (6 bytes); wifi_store_save_bssid(NULL o
 * 0xFF..) lo borra y el hub vuelve a conectar por SSID. */
esp_err_t wifi_store_save_bssid(const uint8_t bssid[6]);

/* ESP_OK y out relleno, o ESP_ERR_NOT_FOUND si no hay credenciales. */
esp_err_t wifi_store_load(wifi_credentials_t *out);

/* Borra ssid y password del namespace. */
esp_err_t wifi_store_clear(void);

/* true si hay credenciales guardadas. */
bool wifi_store_present(void);
