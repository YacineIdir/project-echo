idf_component_register(SRCS "radio_link.c" "link_wifi.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_timer
                                     radio_commands radio_puzzle radio_player)
