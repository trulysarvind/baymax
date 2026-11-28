// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "app_care.h"

/* Open a local camera preview. Call again after capture to take another photo. */
bool app_evidence_preview(esp_gsp_handle_t ui, uint16_t canvas_bind, bool patient_wound);
bool app_evidence_lock(void);
bool app_evidence_send(void);
void app_evidence_end(void);
care_evidence_status_t app_evidence_status(void);
care_frame_guide_t app_evidence_guide(void);
