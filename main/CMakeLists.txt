idf_component_register(SRCS "main.c"
                    INCLUDE_DIRS "."
                    PRIV_REQUIRES adc_input radio_puzzle audio_engine led_feedback radio_commands radio_link radio_player
                                  esp_driver_gpio esp_driver_dac
                )
