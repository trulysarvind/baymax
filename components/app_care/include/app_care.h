// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdint.h>
#include "esp_gsp.h"

typedef enum {
    CARE_ADULT,
    CARE_CHILD,
    CARE_SOOTHE,
    CARE_OFFICER,
} care_mode_t;

typedef enum {
    CARE_VOICE_IDLE,
    CARE_VOICE_CONNECTING,
    CARE_VOICE_LIVE,
    CARE_VOICE_UNAVAILABLE,
    CARE_VOICE_DISCONNECTED,
} care_voice_status_t;

typedef enum {
    CARE_EVIDENCE_IDLE,
    CARE_EVIDENCE_STARTING,
    CARE_EVIDENCE_LIVE,
    CARE_EVIDENCE_CAPTURING,
    CARE_EVIDENCE_FROZEN,
    CARE_EVIDENCE_SENDING,
    CARE_EVIDENCE_SAVED,
    CARE_EVIDENCE_FAILED,
} care_evidence_status_t;

typedef enum {
    CARE_FRAME_GUIDE_NONE,
    CARE_FRAME_GUIDE_ALIGN,
    CARE_FRAME_GUIDE_DARK,
    CARE_FRAME_GUIDE_STEADY,
} care_frame_guide_t;

typedef struct app_care *app_care_handle_t;

typedef struct {
    uint64_t (*now_ms)(void);
    bool (*voice_start)(care_mode_t mode);
    void (*voice_stop)(void);
    care_voice_status_t (*voice_status)(void);
    void (*reminder_chime)(void);
    bool (*evidence_preview)(esp_gsp_handle_t ui, uint16_t canvas_bind, bool patient_wound);
    bool (*evidence_lock)(void);
    bool (*evidence_send)(void);
    void (*evidence_end)(void);
    care_evidence_status_t (*evidence_status)(void);
    care_frame_guide_t (*evidence_guide)(void);
    void (*insulin_label_prompt)(void);
} app_care_platform_t;

/* The caller owns ui, which must outlive the controller. Callbacks may not block. */
esp_gsp_err_t app_care_create(esp_gsp_handle_t ui, const app_care_platform_t *platform,
                              app_care_handle_t *out_handle);

/* Call only after the UI event loop stops. */
esp_gsp_err_t app_care_destroy(app_care_handle_t *handle);
