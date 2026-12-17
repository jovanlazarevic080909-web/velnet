idf_component_register(SRCS "main.c" "discovery.c" "json.c" "lan.c" "wlan.c" "ble.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES bt esp_eth esp_netif esp_wifi esp_event
                                     nvs_flash esp_driver_spi esp_driver_gpio esp_timer)
