idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    PRIV_INCLUDE_DIRS "../managed_components/espressif__esp_board_manager/devices/dev_audio_codec"
    REQUIRES av_processor_v2 esp_board_manager esp_wifi esp_event esp_netif nvs_flash
)
