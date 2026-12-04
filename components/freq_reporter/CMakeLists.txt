idf_component_register(SRCS "freq_reporter.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_wifi esp_netif esp_event esp_http_client nvs_flash esp_timer radio_puzzle)
