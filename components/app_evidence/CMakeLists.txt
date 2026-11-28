idf_component_register(
    SRCS "app_evidence.c"
    INCLUDE_DIRS "include"
    REQUIRES app_care
    PRIV_REQUIRES app_voice esp_driver_jpeg esp_driver_ppa esp_http_client esp_mm freertos log mbedtls
                  mosaico_module_camera mosaico_module_interact mosaico_module_matrix_led mosaico_module_mgr
)
