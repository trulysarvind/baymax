// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "app_care.h"
#include "esp_err.h"

esp_err_t app_voice_init(void);

/* UI callbacks. Each returns promptly; the voice worker owns the session. */
bool app_voice_start(care_mode_t mode);
void app_voice_stop(void);
care_voice_status_t app_voice_status(void);
void app_voice_chime(void);
void app_voice_frame_guide(care_frame_guide_t guide);
void app_voice_photo_sent(void);
void app_voice_insulin_label(void);

/* The configured laptop HTTPS trust anchor, or NULL when unavailable. */
const char *app_voice_host_certificate(void);
