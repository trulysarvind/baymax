idf_component_register(SRCS "main.c" "device_input.c"
    PRIV_REQUIRES app_display app_care app_evidence app_voice esp_iris esp_mosaico_app_recovery
        esp_mosaico_gsp_bundle esp_mosaico_gsp_iris esp_timer nvs_flash log)
