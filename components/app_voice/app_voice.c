// SPDX-License-Identifier: Apache-2.0

#include "app_voice.h"

#include "voice_audio.h"

#if TULI_HAS_AGORA
#include <stdatomic.h>
#include <string.h>

#include "agora_rtc_api.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "voice_network.h"

#define JOIN_TIMEOUT_US (14 * 1000000LL)
#define NETWORK_TIMEOUT_US (10 * 1000000LL)

static const char *TAG = "tuli_voice";

static struct {
    QueueHandle_t requests;
    atomic_int status;
    atomic_bool busy;
    atomic_bool stop;
    atomic_bool joined;
    atomic_bool agent_present;
    atomic_bool link_failed;
    atomic_bool saw_remote_packet;
    atomic_bool received_audio;
    atomic_uint connection;
    atomic_uint agent_uid;
    bool rtc_ready;
    bool rtc_init_failed;
    char rtc_app_id[33];
    voice_session_t session;
    int16_t capture[TULI_AUDIO_SAMPLES * TULI_AEC_CHANNELS];
} voice;

static bool current(connection_id_t connection)
{
    return connection == atomic_load(&voice.connection) && !atomic_load(&voice.stop);
}

static void on_join(connection_id_t connection, uint32_t uid, int elapsed_ms)
{
    (void)uid;
    (void)elapsed_ms;
    if (current(connection)) {
        atomic_store(&voice.joined, true);
        ESP_LOGI(TAG, "Agora RTC channel joined");
    }
}

static void on_agent(connection_id_t connection, uint32_t uid, int elapsed_ms)
{
    (void)elapsed_ms;
    if (current(connection) && uid == atomic_load(&voice.agent_uid)) {
        atomic_store(&voice.agent_present, true);
    }
}

static void on_lost(connection_id_t connection)
{
    if (current(connection)) {
        atomic_store(&voice.link_failed, true);
    }
}

static void on_agent_offline(connection_id_t connection, uint32_t uid, int reason)
{
    (void)reason;
    if (uid == atomic_load(&voice.agent_uid)) {
        on_lost(connection);
    }
}

static void on_peer_audio(connection_id_t connection, uint32_t uid, uint16_t timestamp,
                          const void *data, size_t bytes, const audio_frame_info_t *format)
{
    (void)timestamp;
    if (!current(connection)) {
        return;
    }
    if (!atomic_exchange(&voice.saw_remote_packet, true)) {
        ESP_LOGI(TAG, "Agora downlink packet (uid=%lu, type=%d, bytes=%u)",
                 (unsigned long)uid, format ? (int)format->data_type : -1, (unsigned)bytes);
    }
    if (uid == atomic_load(&voice.agent_uid) && data &&
            format && format->data_type == AUDIO_DATA_TYPE_PCM) {
        atomic_store(&voice.agent_present, true);
        if (!atomic_exchange(&voice.received_audio, true)) {
            ESP_LOGI(TAG, "First Agora audio received");
        }
        voice_audio_enqueue(data, bytes);
    }
}

static void on_error(connection_id_t connection, int code, const char *message)
{
    (void)message;
    if (current(connection)) {
        ESP_LOGW(TAG, "Agora RTC reported error %d", code);
    }
}

static bool open_rtc(const char *app_id)
{
    if (!voice.rtc_ready && !voice.rtc_init_failed) {
        static const agora_rtc_event_handler_t callbacks = {
            .on_join_channel_success = on_join,
            .on_user_joined = on_agent,
            .on_user_offline = on_agent_offline,
            .on_connection_lost = on_lost,
            .on_audio_data = on_peer_audio,
            .on_error = on_error,
        };
        rtc_service_option_t options = {.area_code = AREA_CODE_GLOB};
        options.log_cfg.log_level = RTC_LOG_ERROR;
        memcpy(voice.rtc_app_id, app_id, sizeof(voice.rtc_app_id));
        const int err = agora_rtc_init(voice.rtc_app_id, &callbacks, &options);
        voice.rtc_ready = err == 0;
        voice.rtc_init_failed = !voice.rtc_ready;
        if (err != 0) {
            ESP_LOGW(TAG, "Agora RTC initialization failed (%d)", err);
        }
    }
    return voice.rtc_ready && strcmp(voice.rtc_app_id, app_id) == 0;
}

static bool connect_rtc(const voice_session_t *session, bool quiet)
{
    connection_id_t connection = CONNECTION_ID_INVALID;
    if (agora_rtc_create_connection(&connection) < 0) {
        return false;
    }
    rtc_channel_options_t options = {
        .auto_subscribe_audio = false,
        .enable_audio_jitter_buffer = true,
        .enable_audio_decode = true,
        .enable_audio_downlink_aec = true,
        .audio_codec_opt = {
            .audio_codec_type = AUDIO_CODEC_TYPE_G722,
            .pcm_sample_rate = TULI_AUDIO_RATE,
            .pcm_channel_num = 1,
            .pcm_duration = TULI_AUDIO_FRAME_MS,
        },
    };
    atomic_store(&voice.connection, connection);
    atomic_store(&voice.agent_uid, session->agent_uid);
    atomic_store(&voice.joined, false);
    atomic_store(&voice.agent_present, false);
    atomic_store(&voice.link_failed, false);
    atomic_store(&voice.saw_remote_packet, false);
    atomic_store(&voice.received_audio, false);
    voice_audio_set_live(true, quiet);

    const int joined = agora_rtc_join_channel(connection, session->channel,
                                              session->board_uid, session->token, &options);
    if (joined < 0) {
        ESP_LOGW(TAG, "Agora RTC join failed (%d)", joined);
        return false;
    }
    const int64_t deadline = esp_timer_get_time() + JOIN_TIMEOUT_US;
    while (!atomic_load(&voice.stop) && !atomic_load(&voice.link_failed) &&
            esp_timer_get_time() < deadline) {
        if (atomic_load(&voice.joined) && atomic_load(&voice.agent_present)) {
            /* Subscribe only to the peer assigned by the Tuli session. */
            const int subscribed = agora_rtc_mute_remote_audio(connection, session->agent_uid, false);
            if (subscribed < 0) {
                ESP_LOGW(TAG, "Agora audio subscription failed (%d)", subscribed);
                return false;
            }
            ESP_LOGI(TAG, "Subscribed to Tuli agent audio");
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    return false;
}

static bool wait_for_network(void)
{
    const int64_t deadline = esp_timer_get_time() + NETWORK_TIMEOUT_US;
    while (!voice_network_ready() && !atomic_load(&voice.stop) && esp_timer_get_time() < deadline) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return voice_network_ready() && !atomic_load(&voice.stop);
}

static bool run_session(care_mode_t mode)
{
    if (!wait_for_network()) {
        ESP_LOGW(TAG, "Voice needs Wi-Fi and a synchronized clock");
        return false;
    }
    voice_session_t *session = &voice.session;
    if (voice_session_start(mode, session) != ESP_OK || atomic_load(&voice.stop)) {
        return false;
    }
    if (!open_rtc(session->app_id)) {
        return false;
    }
    if (!voice_audio_open_mic()) {
        ESP_LOGW(TAG, "Microphone unavailable");
        return false;
    }
    if (!connect_rtc(session, mode == CARE_SOOTHE)) {
        voice_audio_close_mic();
        return false;
    }

    atomic_store(&voice.status, CARE_VOICE_LIVE);
    ESP_LOGI(TAG, "Tuli voice session connected");
    const connection_id_t connection = atomic_load(&voice.connection);
    const int64_t deadline = esp_timer_get_time() + (int64_t)session->max_seconds * 1000000;
    audio_frame_info_t frame_info = {.data_type = AUDIO_DATA_TYPE_PCM};
    unsigned failed_frames = 0;
    bool sent_audio = false;
    while (!atomic_load(&voice.stop) && !atomic_load(&voice.link_failed) &&
            esp_timer_get_time() < deadline) {
        if (voice_audio_capture(voice.capture) &&
                !atomic_load(&voice.stop) &&
                agora_rtc_send_audio_data(connection, voice.capture, sizeof(voice.capture), &frame_info) >= 0) {
            failed_frames = 0;
            if (!sent_audio) {
                ESP_LOGI(TAG, "First Agora microphone frame sent");
                sent_audio = true;
            }
        } else if (++failed_frames >= 5) {
            break;
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    voice_audio_close_mic();
    return true;
}

static void session_worker(void *arg)
{
    (void)arg;
    for (;;) {
        care_mode_t mode;
        if (xQueueReceive(voice.requests, &mode, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        const bool was_connected = run_session(mode);
        voice_audio_set_live(false, false);
        const connection_id_t connection = atomic_exchange(&voice.connection, CONNECTION_ID_INVALID);
        if (connection != CONNECTION_ID_INVALID) {
            agora_rtc_leave_channel(connection);
            agora_rtc_destroy_connection(connection);
        }
        const bool ended_by_user = atomic_load(&voice.stop);
        atomic_store(&voice.status, ended_by_user ? CARE_VOICE_IDLE :
                      was_connected ? CARE_VOICE_DISCONNECTED : CARE_VOICE_UNAVAILABLE);
        voice_session_stop(&voice.session);
        mbedtls_platform_zeroize(&voice.session, sizeof(voice.session));
        mbedtls_platform_zeroize(voice.capture, sizeof(voice.capture));
        atomic_store(&voice.busy, false);
    }
}
#endif

esp_err_t app_voice_init(void)
{
    const esp_err_t audio_err = voice_audio_init();
    if (audio_err != ESP_OK) {
        return audio_err;
    }
#if TULI_HAS_AGORA
    const esp_err_t wifi_err = voice_network_init();
    if (wifi_err != ESP_OK) {
        return wifi_err;
    }
    atomic_store(&voice.connection, CONNECTION_ID_INVALID);
    voice.requests = xQueueCreate(1, sizeof(care_mode_t));
    if (!voice.requests) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(session_worker, "tuli_call", 10240, NULL, 5, NULL) != pdPASS) {
        vQueueDelete(voice.requests);
        voice.requests = NULL;
        return ESP_ERR_NO_MEM;
    }
#endif
    return ESP_OK;
}

bool app_voice_start(care_mode_t mode)
{
#if TULI_HAS_AGORA
    if (!voice.requests || atomic_exchange(&voice.busy, true)) {
        return false;
    }
    atomic_store(&voice.stop, false);
    atomic_store(&voice.status, CARE_VOICE_CONNECTING);
    if (xQueueSend(voice.requests, &mode, 0) == pdTRUE) {
        return true;
    }
    atomic_store(&voice.busy, false);
    atomic_store(&voice.status, CARE_VOICE_UNAVAILABLE);
#else
    (void)mode;
#endif
    return false;
}

void app_voice_stop(void)
{
#if TULI_HAS_AGORA
    atomic_store(&voice.stop, true);
    voice_audio_set_live(false, false);
#endif
}

care_voice_status_t app_voice_status(void)
{
#if TULI_HAS_AGORA
    return atomic_load(&voice.status);
#else
    return CARE_VOICE_UNAVAILABLE;
#endif
}

void app_voice_chime(void)
{
    voice_audio_chime();
}

void app_voice_frame_guide(care_frame_guide_t guide)
{
    voice_audio_frame_guide(guide);
}

void app_voice_photo_sent(void)
{
    voice_audio_photo_sent();
}

void app_voice_insulin_label(void)
{
    voice_audio_insulin_label();
}

const char *app_voice_host_certificate(void)
{
#if TULI_HAS_AGORA
    return voice_network_host_certificate();
#else
    return NULL;
#endif
}
