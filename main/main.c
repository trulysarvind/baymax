// SPDX-License-Identifier: Apache-2.0
#include "app_display.h"
#include "app_care.h"
#include "app_evidence.h"
#include "app_voice.h"
#include "device_input.h"
#include "esp_iris.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "iris_ota_support.h"
#include "iris_screen_mirror.h"
#include "nvs_flash.h"
#include "ui_bundle.h"

static const char *TAG = "tuli";

/* The composition root retains owned handles, never controller internals. */
static struct {
    esp_gsp_handle_t ui;
    app_care_handle_t controller;
} application;

static uint64_t monotonic_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}

void app_main(void)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_boot_probe());
    ESP_ERROR_CHECK(nvs_flash_init());
    /* Recovery must remain reachable even when the UI bundle cannot be loaded. */
    iris_ota_support_start();

    esp_gsp_config_t config;
    const esp_err_t err = ui_bundle_open(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GSP UI unavailable (0x%x); Recovery RPC remains active", err);
        return;
    }
    esp_gsp_esp_lcd_config_t display;
    const esp_err_t display_err = app_display_init(&display);
    if (display_err != ESP_OK) {
        ESP_LOGE(TAG, "Display unavailable (0x%x); Recovery RPC remains active", display_err);
        return;
    }
    ESP_ERROR_CHECK(iris_screen_mirror_init());
    ESP_ERROR_CHECK(esp_gsp_esp_lcd_start(&config, &display, &application.ui));
    ESP_ERROR_CHECK(iris_screen_mirror_attach(application.ui));
    const esp_err_t voice_err = app_voice_init();
    if (voice_err != ESP_OK) {
        ESP_LOGW(TAG, "Voice/audio setup unavailable: %s", esp_err_to_name(voice_err));
    }
    const app_care_platform_t platform = {
        .now_ms = monotonic_ms,
        .voice_start = app_voice_start,
        .voice_stop = app_voice_stop,
        .voice_status = app_voice_status,
        .reminder_chime = app_voice_chime,
        .insulin_label_prompt = app_voice_insulin_label,
        .evidence_preview = app_evidence_preview,
        .evidence_lock = app_evidence_lock,
        .evidence_send = app_evidence_send,
        .evidence_end = app_evidence_end,
        .evidence_status = app_evidence_status,
        .evidence_guide = app_evidence_guide,
    };
    ESP_ERROR_CHECK(app_care_create(application.ui, &platform, &application.controller));
    ESP_ERROR_CHECK_WITHOUT_ABORT(device_input_enable(application.ui));
    ESP_LOGI(TAG, "Tuli care companion ready");
}
