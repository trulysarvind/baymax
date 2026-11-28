set(voice_sources "app_voice.c" "voice_audio.c")
set(voice_requires esp-mosaico-bsp esp_codec_dev log)
set(voice_embed "")
set(voice_certificate "${CMAKE_CURRENT_LIST_DIR}/../../voice/tuli-voice-cert.pem")
# ESP-IDF scans dependencies before the application's CMake variables are available.
if(EXISTS "${voice_certificate}")
    list(APPEND voice_sources "voice_network.c")
    list(APPEND voice_requires agora_rtc app_config cjson esp_event
         esp_http_client esp_netif esp_timer esp_wifi mbedtls)
    set(voice_embed "${voice_certificate}")
endif()
idf_component_register(SRCS ${voice_sources}
    INCLUDE_DIRS "include"
    REQUIRES app_care
    PRIV_REQUIRES ${voice_requires}
    EMBED_FILES "guide_align.pcm" "guide_dark.pcm" "guide_steady.pcm" "guide_sent.pcm" "guide_insulin.pcm"
    EMBED_TXTFILES ${voice_embed})
if(voice_embed)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TULI_HAS_AGORA=1)
endif()
