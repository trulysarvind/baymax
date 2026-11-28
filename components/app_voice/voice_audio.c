// SPDX-License-Identifier: Apache-2.0

#include "voice_audio.h"

#include <stdatomic.h>
#include <string.h>

#include "bsp/audio.h"
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#define PLAYBACK_SAMPLES 320
#define PLAYBACK_BUFFER_BYTES (TULI_AUDIO_SAMPLES * 4)

static struct {
    esp_codec_dev_handle_t speaker;
    esp_codec_dev_handle_t mic;
    StreamBufferHandle_t playback;
    StreamBufferHandle_t reference;
    atomic_bool live;
    atomic_bool quiet;
    atomic_bool chime;
    atomic_bool photo_sent;
    atomic_bool insulin_label;
    atomic_int frame_guide;
    bool mic_signal_logged;
    int16_t capture[TULI_AUDIO_SAMPLES * 2];
    int16_t reference_frame[TULI_AUDIO_SAMPLES];
    int16_t mono[PLAYBACK_SAMPLES];
    int16_t stereo[PLAYBACK_SAMPLES * 2];
} audio;

extern const uint8_t guide_align_start[] asm("_binary_guide_align_pcm_start");
extern const uint8_t guide_align_end[] asm("_binary_guide_align_pcm_end");
extern const uint8_t guide_dark_start[] asm("_binary_guide_dark_pcm_start");
extern const uint8_t guide_dark_end[] asm("_binary_guide_dark_pcm_end");
extern const uint8_t guide_steady_start[] asm("_binary_guide_steady_pcm_start");
extern const uint8_t guide_steady_end[] asm("_binary_guide_steady_pcm_end");
extern const uint8_t guide_sent_start[] asm("_binary_guide_sent_pcm_start");
extern const uint8_t guide_sent_end[] asm("_binary_guide_sent_pcm_end");
extern const uint8_t guide_insulin_start[] asm("_binary_guide_insulin_pcm_start");
extern const uint8_t guide_insulin_end[] asm("_binary_guide_insulin_pcm_end");

static const struct {
    const uint8_t *start;
    const uint8_t *end;
} guides[] = {
    [CARE_FRAME_GUIDE_ALIGN] = {guide_align_start, guide_align_end},
    [CARE_FRAME_GUIDE_DARK] = {guide_dark_start, guide_dark_end},
    [CARE_FRAME_GUIDE_STEADY] = {guide_steady_start, guide_steady_end},
};

static const esp_codec_dev_sample_info_t format = {
    .sample_rate = TULI_AUDIO_RATE,
    .bits_per_sample = 16,
    .channel = 2,
};

static int play_samples(size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        audio.stereo[i * 2] = audio.mono[i];
        audio.stereo[i * 2 + 1] = audio.mono[i];
    }
    return esp_codec_dev_write(audio.speaker, audio.stereo, count * 2 * sizeof(int16_t));
}

static void play_chime(void)
{
    static const unsigned notes[] = {523, 659};
    for (unsigned note = 0; note < sizeof(notes) / sizeof(notes[0]); ++note) {
        const unsigned period = TULI_AUDIO_RATE / notes[note];
        for (unsigned frame = 0; frame < 6 && !atomic_load(&audio.live); ++frame) {
            for (unsigned i = 0; i < PLAYBACK_SAMPLES; ++i) {
                const unsigned position = (frame * PLAYBACK_SAMPLES + i) % period;
                const int triangle = position <= period / 2 ? (int)position : (int)(period - position);
                const int tail = (int)((6 - frame) * PLAYBACK_SAMPLES - i);
                audio.mono[i] = (int16_t)((4 * triangle - (int)period) * tail / (int)period);
            }
            play_samples(PLAYBACK_SAMPLES);
        }
    }
}

static void play_clip(const uint8_t *cursor, const uint8_t *end, care_frame_guide_t guide)
{
    size_t remaining = (uintptr_t)end - (uintptr_t)cursor;

    /* Use the same playback task as RTC so a camera hint cannot mix into a call. */
    while (remaining && !atomic_load(&audio.live) &&
           (guide == CARE_FRAME_GUIDE_NONE || atomic_load(&audio.frame_guide) == (int)guide)) {
        const size_t bytes = remaining < sizeof(audio.mono) ? remaining : sizeof(audio.mono);
        memcpy(audio.mono, cursor, bytes);
        if (play_samples(bytes / sizeof(int16_t)) != ESP_CODEC_DEV_OK) {
            return;
        }
        cursor += bytes;
        remaining -= bytes;
    }
    if (!remaining) {
        ESP_LOGI("tuli_voice_audio", "Spoken local cue played (%d)", guide);
    }
}

static void speaker_worker(void *arg)
{
    (void)arg;
    int volume = 0;
    bool was_live = false;
    bool played_voice = false;
    care_frame_guide_t last_guide = CARE_FRAME_GUIDE_NONE;
    for (;;) {
        const size_t bytes = xStreamBufferReceive(audio.playback, audio.mono, sizeof(audio.mono),
                                                  pdMS_TO_TICKS(30));
        if (atomic_load(&audio.live)) {
            last_guide = CARE_FRAME_GUIDE_NONE;
            atomic_store(&audio.photo_sent, false);
            atomic_store(&audio.insulin_label, false);
            const int requested = atomic_load(&audio.quiet) ? 55 : 75;
            if (!was_live || volume != requested) {
                esp_codec_dev_set_out_vol(audio.speaker, requested);
                volume = requested;
            }
            was_live = true;
            const size_t samples = bytes / sizeof(int16_t);
            if (samples == 0 || play_samples(samples) != ESP_CODEC_DEV_OK) {
                continue;
            }
            if (!played_voice) {
                for (size_t i = 0; i < samples && !played_voice; ++i) {
                    played_voice = audio.mono[i] != 0;
                }
                if (played_voice) {
                    ESP_LOGI("tuli_voice_audio", "First Agora speech samples written to the speaker");
                }
            }
            if (audio.reference && atomic_load(&audio.live) &&
                    xStreamBufferSpacesAvailable(audio.reference) >= bytes) {
                xStreamBufferSend(audio.reference, audio.mono, bytes, 0);
            }
        } else {
            was_live = false;
            played_voice = false;
            const bool insulin_label = atomic_exchange(&audio.insulin_label, false);
            if (insulin_label || atomic_exchange(&audio.photo_sent, false)) {
                if (volume != 68) {
                    esp_codec_dev_set_out_vol(audio.speaker, 68);
                    volume = 68;
                }
                play_clip(insulin_label ? guide_insulin_start : guide_sent_start,
                          insulin_label ? guide_insulin_end : guide_sent_end, CARE_FRAME_GUIDE_NONE);
                continue;
            }
            const care_frame_guide_t guide = atomic_load(&audio.frame_guide);
            if (guide != last_guide) {
                last_guide = guide;
                if (guide > CARE_FRAME_GUIDE_NONE && (unsigned)guide < sizeof(guides) / sizeof(guides[0])) {
                    if (volume != 68) {
                        esp_codec_dev_set_out_vol(audio.speaker, 68);
                        volume = 68;
                    }
                    play_clip(guides[guide].start, guides[guide].end, guide);
                    continue;
                }
            }
            if (!atomic_exchange(&audio.chime, false)) {
                continue;
            }
            if (volume != 60) {
                esp_codec_dev_set_out_vol(audio.speaker, 60);
                volume = 60;
            }
            play_chime();
        }
    }
}

esp_err_t voice_audio_init(void)
{
    audio.playback = xStreamBufferCreate(PLAYBACK_BUFFER_BYTES, sizeof(int16_t));
    if (!audio.playback) {
        return ESP_ERR_NO_MEM;
    }
#if TULI_HAS_AGORA
    audio.reference = xStreamBufferCreate(PLAYBACK_BUFFER_BYTES, sizeof(int16_t));
    if (!audio.reference) {
        vStreamBufferDelete(audio.playback);
        audio.playback = NULL;
        return ESP_ERR_NO_MEM;
    }
#endif
    audio.speaker = bsp_audio_codec_speaker_init();
    esp_codec_dev_sample_info_t speaker_format = format;
    if (!audio.speaker || esp_codec_dev_open(audio.speaker, &speaker_format) != ESP_CODEC_DEV_OK) {
        if (audio.reference) vStreamBufferDelete(audio.reference);
        vStreamBufferDelete(audio.playback);
        audio.playback = NULL;
        return ESP_FAIL;
    }
    if (xTaskCreate(speaker_worker, "tuli_speaker", 4096, NULL, 5, NULL) != pdPASS) {
        esp_codec_dev_close(audio.speaker);
        if (audio.reference) vStreamBufferDelete(audio.reference);
        vStreamBufferDelete(audio.playback);
        audio.playback = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool voice_audio_open_mic(void)
{
    if (!audio.playback) {
        return false;
    }
    if (!audio.mic) {
        audio.mic = bsp_audio_codec_microphone_init();
    }
    esp_codec_dev_sample_info_t mic_format = format;
    if (!audio.mic || esp_codec_dev_open(audio.mic, &mic_format) != ESP_CODEC_DEV_OK) {
        return false;
    }
    esp_codec_dev_set_in_gain(audio.mic, 27.0f);
    audio.mic_signal_logged = false;
    return true;
}

void voice_audio_close_mic(void)
{
    esp_codec_dev_close(audio.mic);
}

bool voice_audio_capture(int16_t *mic_and_reference)
{
    if (esp_codec_dev_read(audio.mic, audio.capture, sizeof(audio.capture)) != ESP_CODEC_DEV_OK) {
        return false;
    }
    const size_t reference_bytes = xStreamBufferReceive(audio.reference, audio.reference_frame,
                                                         sizeof(audio.reference_frame), 0);
    const size_t reference_samples = reference_bytes / sizeof(int16_t);
    /* RTSA downlink AEC takes interleaved microphone and played reference. */
    for (size_t i = 0; i < TULI_AUDIO_SAMPLES; ++i) {
        mic_and_reference[i * TULI_AEC_CHANNELS] = audio.capture[i * 2];
        mic_and_reference[i * TULI_AEC_CHANNELS + 1] = i < reference_samples ? audio.reference_frame[i] : 0;
    }
    if (!audio.mic_signal_logged) {
        uint32_t magnitude = 0;
        for (size_t i = 0; i < TULI_AUDIO_SAMPLES; ++i) {
            const int32_t sample = audio.capture[i * 2];
            magnitude += sample < 0 ? -sample : sample;
        }
        if (magnitude >= 180 * TULI_AUDIO_SAMPLES) {
            ESP_LOGI("tuli_voice_audio", "Microphone input signal detected");
            audio.mic_signal_logged = true;
        }
    }
    return true;
}

void voice_audio_enqueue(const void *data, size_t bytes)
{
    if (atomic_load(&audio.live) && bytes % sizeof(int16_t) == 0 &&
            xStreamBufferSpacesAvailable(audio.playback) >= bytes) {
        xStreamBufferSend(audio.playback, data, bytes, 0);
    }
}

void voice_audio_set_live(bool live, bool quiet)
{
    if (live && audio.reference) {
        xStreamBufferReset(audio.reference);
    }
    atomic_store(&audio.quiet, quiet);
    atomic_store(&audio.live, live);
}

void voice_audio_chime(void)
{
    if (audio.playback) {
        atomic_store(&audio.chime, true);
    }
}

void voice_audio_frame_guide(care_frame_guide_t guide)
{
    atomic_store(&audio.frame_guide, guide);
}

void voice_audio_photo_sent(void)
{
    atomic_store(&audio.photo_sent, true);
}

void voice_audio_insulin_label(void)
{
    atomic_store(&audio.insulin_label, true);
}
