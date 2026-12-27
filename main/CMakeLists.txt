idf_component_register(SRCS "main.c" "ssd1306.c" "crypto.c"
                            "protocol_ota.c" "ota_crypto.c"
                            "ota_receiver.c" "ota_gateway.c"
                       INCLUDE_DIRS "."
                       REQUIRES mbedtls esp_http_client json)
