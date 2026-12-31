idf_component_register(SRCS "main.c" "ssd1306.c" "crypto.c" "device_key.c"
                            "protocol_ota.c" "ota_crypto.c"
                            "ota_receiver.c" "ota_gateway.c" "wifi_store.c"
                       INCLUDE_DIRS "."
                       REQUIRES console driver esp_wifi esp_netif esp_event
                                esp_timer nvs_flash app_update esp_partition
                                spi_flash mbedtls esp_http_client json)
