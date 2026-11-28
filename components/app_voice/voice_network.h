// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_care.h"
#include "esp_err.h"

typedef struct {
    char app_id[33];
    char channel[65];
    char token[1100];
    char handle[49];
    uint32_t board_uid;
    uint32_t agent_uid;
    unsigned max_seconds;
} voice_session_t;

esp_err_t voice_network_init(void);
bool voice_network_ready(void);
const char *voice_network_host_certificate(void);
esp_err_t voice_session_start(care_mode_t mode, voice_session_t *session);
void voice_session_stop(const voice_session_t *session);
