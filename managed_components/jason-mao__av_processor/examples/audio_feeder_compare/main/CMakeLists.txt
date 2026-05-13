idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES av_processor_v2 esp_board_manager_adapter esp_driver_uart console nvs_flash
)
