idf_component_register(SRCS "audio_engine.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_dac radio_puzzle
                       PRIV_REQUIRES adc_input dsp esp_timer radio_commands)
