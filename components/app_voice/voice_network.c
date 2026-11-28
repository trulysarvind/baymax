// SPDX-License-Identifier: Apache-2.0

#include "voice_network.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app_config.h"
#include "cJSON.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "mbedtls/platform_util.h"
#include "sdkconfig.h"

#define MAX_HTTP_BODY 1600

extern const uint8_t host_cert_start[] asm("_binary_tuli_voice_cert_pem_start");

const char *voice_network_host_certificate(void)
{
    return (const char *)host_cert_start;
}

static const char *TAG = "tuli_voice_net";

static struct {
    atomic_bool online;
    bool sntp_started;
    bool configured;
    char result[MAX_HTTP_BODY];
    size_t received;
} net;

static void network_event(void *arg, esp_event_base_t type, int32_t id, void *data)
{
    (void)arg;
    (void)data;
    if (type == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (type == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        atomic_store(&net.online, false);
        esp_wifi_connect();
    } else if (type == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        if (!net.sntp_started) {
            esp_sntp_config_t ntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            net.sntp_started = esp_netif_sntp_init(&ntp) == ESP_OK;
        }
        atomic_store(&net.online, true);
        ESP_LOGI(TAG, "Connected using the saved Vibe Mode Wi-Fi");
    }
}

esp_err_t voice_network_init(void)
{
    if (strncmp(CONFIG_TULI_VOICE_URL, "https://", 8) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    app_config_wifi_t saved = {0};
    esp_err_t err = app_config_load_wifi(&saved);
    if (err != ESP_OK) {
        return err;
    }
    wifi_config_t wifi = {0};
    memcpy(wifi.sta.ssid, saved.ssid, strlen(saved.ssid));
    memcpy(wifi.sta.password, saved.password, strlen(saved.password));
    mbedtls_platform_zeroize(&saved, sizeof(saved));

    err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        goto done;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        goto done;
    }
    if (!esp_netif_create_default_wifi_sta()) {
        err = ESP_ERR_NO_MEM;
        goto done;
    }
    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init);
    if (err == ESP_OK) err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_STA, &wifi);
    if (err == ESP_OK) err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, network_event, NULL);
    if (err == ESP_OK) err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, network_event, NULL);
    if (err == ESP_OK) err = esp_wifi_start();
    if (err == ESP_OK) err = esp_wifi_set_ps(WIFI_PS_NONE);
    net.configured = err == ESP_OK;

done:
    mbedtls_platform_zeroize(&wifi, sizeof(wifi));
    return err;
}

bool voice_network_ready(void)
{
    return net.configured && atomic_load(&net.online) && time(NULL) >= 1700000000;
}

static esp_err_t on_http(esp_http_client_event_t *event)
{
    if (event->event_id == HTTP_EVENT_ON_DATA) {
        const size_t bytes = event->data_len;
        if (bytes >= sizeof(net.result) - net.received) {
            return ESP_ERR_INVALID_SIZE;
        }
        memcpy(net.result + net.received, event->data, bytes);
        net.received += bytes;
        net.result[net.received] = '\0';
    }
    return ESP_OK;
}

static esp_err_t post(const char *path, const char *body)
{
    const char base[] = CONFIG_TULI_VOICE_URL;
    char url[sizeof(base) + 16];
    snprintf(url, sizeof(url), "%s%s", base, path);
    const esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .cert_pem = (const char *)host_cert_start,
        .event_handler = on_http,
        .timeout_ms = 13000,
        .disable_auto_redirect = true,
    };
    net.received = 0;
    net.result[0] = '\0';
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        return ESP_ERR_NO_MEM;
    }
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, body, strlen(body));
    esp_err_t err = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "Private voice service request failed (HTTP %d, %s)", status, esp_err_to_name(err));
        if (err == ESP_OK) err = ESP_FAIL;
    }
    esp_http_client_cleanup(client);
    return err;
}

static bool get_string(cJSON *root, const char *key, char *out, size_t size)
{
    const cJSON *field = cJSON_GetObjectItemCaseSensitive(root, key);
    const char *value = cJSON_GetStringValue(field);
    if (!value || value[0] == '\0' || strlen(value) >= size) {
        return false;
    }
    strcpy(out, value);
    return true;
}

static unsigned get_number(cJSON *root, const char *key)
{
    const cJSON *field = cJSON_GetObjectItemCaseSensitive(root, key);
    return field && cJSON_IsNumber(field) && field->valueint > 0 ? (unsigned)field->valueint : 0;
}

esp_err_t voice_session_start(care_mode_t mode, voice_session_t *session)
{
    static const char *const modes[] = {"adult", "child", "soothe", "officer"};
    char body[56];
    if ((unsigned)mode >= sizeof(modes) / sizeof(modes[0])) {
        return ESP_ERR_INVALID_ARG;
    }
    snprintf(body, sizeof(body), "{\"mode\":\"%s\"%s}", modes[mode],
             mode == CARE_OFFICER ? ",\"captureDraft\":true" : "");
    esp_err_t err = post("/voice/start", body);
    if (err != ESP_OK) {
        goto done;
    }
    cJSON *root = cJSON_ParseWithLength(net.result, net.received + 1);
    const bool valid = root &&
        get_string(root, "handle", session->handle, sizeof(session->handle)) &&
        get_string(root, "appId", session->app_id, sizeof(session->app_id)) &&
        get_string(root, "channel", session->channel, sizeof(session->channel)) &&
        get_string(root, "rtcToken", session->token, sizeof(session->token));
    if (root) {
        session->board_uid = get_number(root, "boardUid");
        session->agent_uid = get_number(root, "agentUid");
        session->max_seconds = get_number(root, "maxSeconds");
    }
    cJSON_Delete(root);
    if (!valid || !session->board_uid || !session->agent_uid ||
            session->max_seconds == 0 || session->max_seconds > 180) {
        err = ESP_ERR_INVALID_RESPONSE;
    }

done:
    mbedtls_platform_zeroize(net.result, sizeof(net.result));
    return err;
}

void voice_session_stop(const voice_session_t *session)
{
    if (strlen(session->handle) != 48 || strspn(session->handle, "0123456789abcdef") != 48) {
        return;
    }
    char body[64];
    snprintf(body, sizeof(body), "{\"handle\":\"%s\"}", session->handle);
    post("/voice/stop", body);
    mbedtls_platform_zeroize(body, sizeof(body));
    mbedtls_platform_zeroize(net.result, sizeof(net.result));
}
