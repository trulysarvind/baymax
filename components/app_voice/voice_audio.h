// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_care.h"
#include "esp_err.h"

#define TULI_AUDIO_RATE 16000
#define TULI_AUDIO_FRAME_MS 60
#define TULI_AUDIO_SAMPLES (TULI_AUDIO_RATE * TULI_AUDIO_FRAME_MS / 1000)
#define TULI_AEC_CHANNELS 2

esp_err_t voice_audio_init(void);
bool voice_audio_open_mic(void);
void voice_audio_close_mic(void);
bool voice_audio_capture(int16_t *mic_and_reference);
void voice_audio_enqueue(const void *data, size_t bytes);
void voice_audio_set_live(bool live, bool quiet);
void voice_audio_chime(void);
void voice_audio_frame_guide(care_frame_guide_t guide);
void voice_audio_photo_sent(void);
void voice_audio_insulin_label(void);
