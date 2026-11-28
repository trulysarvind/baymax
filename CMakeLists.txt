cmake_minimum_required(VERSION 3.16)
set(MOSAICO_UTILS_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../submodule/esp-mosaico-utils")
set(MOSAICO_BSP_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../submodule/esp-mosaico-bsp")
if(NOT SDKCONFIG)
    set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig")
endif()
if(NOT SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.application.defaults")
endif()
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.local.defaults")
    list(APPEND SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.local.defaults")
endif()
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/voice/tuli-voice-cert.pem")
    set(TULI_AGORA_SDK "${CMAKE_CURRENT_LIST_DIR}/../../../.toolchain/mybot-esp32s31"
        CACHE PATH "Path to the pinned mybot-esp32s31 reference")
    set(TULI_AGORA_STACK "${TULI_AGORA_SDK}/components/mybot_stack")
    set(TULI_AGORA_ENABLED TRUE)
    list(APPEND EXTRA_COMPONENT_DIRS "${TULI_AGORA_STACK}/aosl" "${TULI_AGORA_STACK}/agora_rtc")
endif()
include("${MOSAICO_UTILS_ROOT}/mosaico-tools/cmake/gsp_compiler.cmake")
list(APPEND EXTRA_COMPONENT_DIRS
    "${MOSAICO_UTILS_ROOT}/mosaico-tools/components/esp_mosaico_app_recovery"
    "${MOSAICO_UTILS_ROOT}/mosaico-tools/components/esp_mosaico_gsp_bundle"
    "${MOSAICO_UTILS_ROOT}/mosaico-tools/components/esp_mosaico_gsp_iris")
include("${MOSAICO_UTILS_ROOT}/mosaico-tools/cmake/mosaico_idf_project.cmake")
project(tuli VERSION 1.1.0)
if(TULI_AGORA_ENABLED)
    idf_component_get_property(TULI_AOSL_LIBRARY aosl COMPONENT_LIB)
    get_filename_component(TULI_AOSL_THREAD "${TULI_AGORA_STACK}/aosl/kernel/thread.c" REALPATH)
    # The pinned AOSL intentionally shortens long thread names with snprintf.
    set_property(SOURCE "${TULI_AOSL_THREAD}" TARGET_DIRECTORY ${TULI_AOSL_LIBRARY}
        APPEND PROPERTY COMPILE_OPTIONS "-Wno-error=format-truncation")
endif()
include("${MOSAICO_UTILS_ROOT}/mosaico-tools/cmake/system_update.cmake")
