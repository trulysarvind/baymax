// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_care.h"

typedef enum {
    CARE_HOME,
    CARE_TALK,
    CARE_VOICE_CONSENT,
    CARE_VOICE_SESSION,
    CARE_ADULT_TOUCH,
    CARE_CHILD_TOUCH,
    CARE_FEELING_OK,
    CARE_ADULT_SUPPORT,
    CARE_CHILD_SUPPORT,
    CARE_WOUND_FIRST,
    CARE_WOUND_CHANGES,
    CARE_WOUND_EMERGENCY,
    CARE_WOUND_TODAY,
    CARE_WOUND_UNSURE,
    CARE_WOUND_FOLLOWUP,
    CARE_REMINDERS,
    CARE_REMINDER_DELAY,
    CARE_REMINDER_ACTIVE,
    CARE_REMINDER_DUE,
    CARE_EVIDENCE,
    CARE_WOUND_DIABETES,
    CARE_WOUND_DIABETIC_FOOT,
    CARE_OFFICER_HANDOFF,
    CARE_INSULIN_START,
    CARE_INSULIN_PAUSE,
    CARE_INSULIN_FINISH,
    CARE_PAGE_COUNT,
} care_page_t;

typedef enum {
    CARE_PATIENT_PROFILE,
    CARE_OFFICER_PROFILE,
} care_profile_t;

typedef enum {
    CARE_WATER,
    CARE_DRESSING,
    CARE_CHECK_IN,
    CARE_REMINDER_COUNT,
} care_reminder_t;

typedef enum {
    CARE_EFFECT_NONE,
    CARE_EFFECT_START_VOICE,
    CARE_EFFECT_STOP_VOICE,
    CARE_EFFECT_START_EVIDENCE,
    CARE_EFFECT_LOCK_EVIDENCE,
    CARE_EFFECT_SEND_EVIDENCE,
    CARE_EFFECT_END_EVIDENCE,
    CARE_EFFECT_END_EVIDENCE_AND_REVIEW_LABEL,
} care_effect_t;

typedef struct {
    care_page_t page;
    care_page_t reminder_origin;
    care_page_t interrupted_page;
    care_voice_status_t voice;
    care_mode_t mode;
    care_profile_t profile;
    care_evidence_status_t evidence;
    care_frame_guide_t evidence_guide;
    bool evidence_send_failed;
    bool evidence_label_review;
    care_reminder_t selected;
    care_reminder_t due;
    uint64_t deadline[CARE_REMINDER_COUNT]; /* Monotonic milliseconds, zero when inactive. */
    uint64_t insulin_review_until;
} care_flow_t;

typedef struct {
    const char *section;
    const char *title[2];
    const char *body[3];
    const char *action[3];
    bool warning;
    bool hide_back;
} care_copy_t;

care_effect_t care_home_select(care_flow_t *flow, unsigned row);
care_effect_t care_select(care_flow_t *flow, unsigned row, uint64_t now);
care_effect_t care_back(care_flow_t *flow);
bool care_show_due(care_flow_t *flow, uint64_t now);
bool care_advance_insulin_review(care_flow_t *flow, uint64_t now);
care_copy_t care_get_copy(const care_flow_t *flow, uint64_t now, char *remaining, unsigned capacity);
const char *care_mode_name(care_mode_t mode);
