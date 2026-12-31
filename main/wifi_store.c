/*
 * wifi_store.c - persistencia de credenciales Wi-Fi del hub en NVS.
 *
 * Privacidad: el SSID y la password nunca se loguean; solo se confirma
 * que el guardado/borrado ocurrio. Los valores viven en la flash del
 * chip y solo salen de aqui hacia esp_wifi_set_config().
 */
#include <string.h>

#include "esp_log.h"
#include "nvs.h"

#include "wifi_store.h"

static const char *TAG = "wifi_store";

esp_err_t wifi_store_save(const char *ssid, const char *pass)
{
    if (ssid == NULL || pass == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t ssid_len = strlen(ssid);
    size_t pass_len = strlen(pass);
    if (ssid_len == 0 || ssid_len > WIFI_STORE_MAX_SSID ||
        pass_len == 0 || pass_len > WIFI_STORE_MAX_PASS) {
        ESP_LOGW(TAG, "credenciales rechazadas: ssid (1..%d) o password (1..%d) invalidos",
                 WIFI_STORE_MAX_SSID, WIFI_STORE_MAX_PASS);
        return ESP_ERR_INVALID_SIZE;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(WIFI_STORE_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, "ssid", ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(h, "pass", pass);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "credenciales Wi-Fi guardadas en NVS");
    }
    return err;
}

esp_err_t wifi_store_load(wifi_credentials_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    memset(out->bssid, 0xFF, sizeof(out->bssid));

    nvs_handle_t h;
    if (nvs_open(WIFI_STORE_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }

    size_t len = sizeof(out->ssid);
    esp_err_t err = nvs_get_str(h, "ssid", out->ssid, &len);
    if (err != ESP_OK) {
        nvs_close(h);
        return (err == ESP_ERR_NVS_NOT_FOUND) ? ESP_ERR_NOT_FOUND : err;
    }
    len = sizeof(out->pass);
    err = nvs_get_str(h, "pass", out->pass, &len);
    if (err == ESP_OK) {
        uint8_t bssid[6];
        size_t blen = sizeof(bssid);
        if (nvs_get_blob(h, "bssid", bssid, &blen) == ESP_OK && blen == 6) {
            memcpy(out->bssid, bssid, 6);
        }
    }
    nvs_close(h);
    if (err != ESP_OK) {
        memset(out, 0, sizeof(*out));
        memset(out->bssid, 0xFF, sizeof(out->bssid));
        return (err == ESP_ERR_NVS_NOT_FOUND) ? ESP_ERR_NOT_FOUND : err;
    }
    return ESP_OK;
}

esp_err_t wifi_store_save_bssid(const uint8_t bssid[6])
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(WIFI_STORE_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    bool unset = true;
    if (bssid != NULL) {
        for (int i = 0; i < 6; i++) {
            if (bssid[i] != 0xFF) {
                unset = false;
                break;
            }
        }
    }
    if (bssid == NULL || unset) {
        (void)nvs_erase_key(h, "bssid");
        err = nvs_commit(h);
    } else {
        err = nvs_set_blob(h, "bssid", bssid, 6);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
    }
    nvs_close(h);
    return err;
}

esp_err_t wifi_store_clear(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(WIFI_STORE_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    (void)nvs_erase_key(h, "ssid");
    (void)nvs_erase_key(h, "pass");
    err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "credenciales Wi-Fi borradas");
    }
    return err;
}

bool wifi_store_present(void)
{
    wifi_credentials_t cred;
    return wifi_store_load(&cred) == ESP_OK;
}
