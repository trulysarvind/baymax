// SPDX-License-Identifier: Apache-2.0

#include "app_care.h"

#include <stdlib.h>

#define GSP_BUNDLE_ENABLE_RAW_IDS
#include "bundle_gsp.h"
#include "care_flow.h"

#define UI_POLL_MS 200

typedef esp_gsp_err_t (*text_setter_t)(esp_gsp_handle_t, const char *);
typedef esp_gsp_err_t (*visible_setter_t)(esp_gsp_handle_t, bool);

struct app_care {
    esp_gsp_handle_t ui;
    app_care_platform_t platform;
    care_flow_t flow;
    void *timer;
    uint64_t rendered_second;
    bool view_dirty;
    char remaining[24];
};

static const text_setter_t body_setters[] = {
    gsp_tuli_body_0_set_text, gsp_tuli_body_1_set_text, gsp_tuli_body_2_set_text,
};

static const text_setter_t action_setters[] = {
    gsp_tuli_action_text_0_set_text, gsp_tuli_action_text_1_set_text, gsp_tuli_action_text_2_set_text,
};

static const visible_setter_t action_visibility[] = {
    gsp_tuli_action_0_set_visible, gsp_tuli_action_1_set_visible, gsp_tuli_action_2_set_visible,
};

static const char *text_or_empty(const char *text)
{
    return text ? text : "";
}

static bool render_camera(struct app_care *app)
{
    esp_gsp_handle_t ui = app->ui;
    const care_copy_t view = care_get_copy(&app->flow, 0, NULL, 0);
    const care_evidence_status_t status = app->flow.evidence;
    const bool has_frame = status != CARE_EVIDENCE_IDLE && status != CARE_EVIDENCE_STARTING &&
                           (status != CARE_EVIDENCE_FAILED || app->flow.evidence_send_failed);
    bool ok = true;
    ok &= gsp_tuli_camera_section_set_text(ui, view.section) == ESP_GSP_OK;
    ok &= gsp_tuli_camera_status_set_text(ui, text_or_empty(view.body[0])) == ESP_GSP_OK;
    ok &= gsp_tuli_camera_viewport_set_visible(ui, has_frame) == ESP_GSP_OK;
    ok &= gsp_tuli_camera_primary_text_set_text(ui, text_or_empty(view.action[0])) == ESP_GSP_OK;
    ok &= gsp_tuli_camera_secondary_text_set_text(ui, text_or_empty(view.action[1])) == ESP_GSP_OK;
    ok &= gsp_tuli_camera_primary_set_visible(ui, view.action[0] != NULL) == ESP_GSP_OK;
    ok &= gsp_tuli_camera_secondary_set_visible(ui, view.action[1] != NULL) == ESP_GSP_OK;
    return ok;
}

static void render(struct app_care *app, uint64_t now)
{
    esp_gsp_handle_t ui = app->ui;
    const bool home = app->flow.page == CARE_HOME;
    const bool camera = app->flow.page == CARE_EVIDENCE;
    bool ok = true;
    if (home) {
        const bool officer = app->flow.profile == CARE_OFFICER_PROFILE;
        ok &= gsp_tuli_patient_selected_set_visible(ui, !officer) == ESP_GSP_OK;
        ok &= gsp_tuli_officer_selected_set_visible(ui, officer) == ESP_GSP_OK;
        ok &= gsp_tuli_home_title_set_text(ui, officer ? "Field notes" : "Let's talk.") == ESP_GSP_OK;
        ok &= gsp_tuli_home_subtitle_set_text(ui, officer ? "Capture what you see." : "I'm here to listen.") == ESP_GSP_OK;
        ok &= gsp_tuli_home_talk_label_set_text(ui, officer ? "Discuss a note" : "Talk with Tuli") == ESP_GSP_OK;
        ok &= gsp_tuli_home_talk_hint_set_text(ui, officer ? "Talk then use Import officer note"
                                                        : "Check in or help someone settle") == ESP_GSP_OK;
        ok &= gsp_tuli_home_capture_label_set_text(ui, officer ? "Check patient" : "Wound check") == ESP_GSP_OK;
        ok &= gsp_tuli_home_capture_hint_set_text(ui, officer ? "Frame and share a wound photo"
                                                           : "Camera and warning-sign checklist") == ESP_GSP_OK;
        ok &= gsp_tuli_wound_icon_set_visible(ui, !officer) == ESP_GSP_OK;
        ok &= gsp_tuli_camera_icon_set_visible(ui, officer) == ESP_GSP_OK;
        ok &= gsp_tuli_patient_reminders_set_visible(ui, !officer) == ESP_GSP_OK;
    } else if (camera) {
        ok &= render_camera(app);
    } else {
        const care_copy_t view = care_get_copy(&app->flow, now, app->remaining, sizeof(app->remaining));
        ok &= gsp_tuli_section_set_text(ui, view.section) == ESP_GSP_OK;
        ok &= gsp_tuli_title_0_set_text(ui, text_or_empty(view.title[0])) == ESP_GSP_OK;
        ok &= gsp_tuli_title_1_set_text(ui, text_or_empty(view.title[1])) == ESP_GSP_OK;
        ok &= gsp_tuli_warning_set_visible(ui, view.warning) == ESP_GSP_OK;
        ok &= gsp_tuli_back_set_visible(ui, !view.hide_back) == ESP_GSP_OK;
        ok &= gsp_tuli_back_text_set_text(ui, view.hide_back ? "" : "Back") == ESP_GSP_OK;
        for (unsigned i = 0; i < 3; ++i) {
            ok &= body_setters[i](ui, text_or_empty(view.body[i])) == ESP_GSP_OK;
            ok &= action_setters[i](ui, text_or_empty(view.action[i])) == ESP_GSP_OK;
            ok &= action_visibility[i](ui, view.action[i] != NULL) == ESP_GSP_OK;
        }
    }
    ok &= gsp_tuli_home_set_visible(ui, home) == ESP_GSP_OK;
    ok &= gsp_tuli_flow_set_visible(ui, !home && !camera) == ESP_GSP_OK;
    ok &= gsp_tuli_camera_set_visible(ui, camera) == ESP_GSP_OK;
    app->view_dirty = !ok;
    app->rendered_second = now / 1000;
}

static void run_effect(struct app_care *app, care_effect_t effect);

static bool poll_evidence(struct app_care *app)
{
    if (app->flow.page != CARE_EVIDENCE || !app->platform.evidence_status) {
        return false;
    }
    const care_evidence_status_t previous = app->flow.evidence;
    if (previous == CARE_EVIDENCE_FAILED || previous == CARE_EVIDENCE_SAVED) {
        return false;
    }
    const care_evidence_status_t status = app->platform.evidence_status();
    if (!app->flow.evidence_label_review && previous == CARE_EVIDENCE_CAPTURING && status == CARE_EVIDENCE_FROZEN) {
        /* Capture and send authorizes this exact frozen frame to be uploaded. */
        app->flow.evidence = CARE_EVIDENCE_SENDING;
        run_effect(app, CARE_EFFECT_SEND_EVIDENCE);
        return true;
    }
    const bool expected = status == CARE_EVIDENCE_FAILED ||
                          (previous == CARE_EVIDENCE_STARTING && status == CARE_EVIDENCE_LIVE) ||
                          (previous == CARE_EVIDENCE_SENDING && status == CARE_EVIDENCE_SAVED);
    if (expected) {
        app->flow.evidence_send_failed = status == CARE_EVIDENCE_FAILED && previous == CARE_EVIDENCE_SENDING;
        app->flow.evidence = status;
    }
    if (app->flow.evidence == CARE_EVIDENCE_LIVE && app->platform.evidence_guide) {
        const care_frame_guide_t guide = app->platform.evidence_guide();
        if (guide != app->flow.evidence_guide) {
            app->flow.evidence_guide = guide;
            return true;
        }
    }
    return expected;
}

static void poll(esp_gsp_handle_t ui, void *ctx)
{
    (void)ui;
    struct app_care *app = ctx;
    const uint64_t now = app->platform.now_ms();
    const bool due = care_show_due(&app->flow, now);
    if (due && app->platform.reminder_chime) {
        app->platform.reminder_chime();
    }
    bool changed = due;
    changed |= care_advance_insulin_review(&app->flow, now);
    if (app->flow.page == CARE_VOICE_SESSION && app->platform.voice_status &&
            app->flow.voice != CARE_VOICE_UNAVAILABLE) {
        const care_voice_status_t status = app->platform.voice_status();
        if (status != app->flow.voice && status != CARE_VOICE_IDLE) {
            app->flow.voice = status;
            changed = true;
        }
    }
    changed |= poll_evidence(app);
    if (changed || app->view_dirty) {
        render(app, now);
    } else if (app->flow.page == CARE_REMINDER_ACTIVE && app->rendered_second != now / 1000) {
        const care_copy_t view = care_get_copy(&app->flow, now, app->remaining, sizeof(app->remaining));
        app->view_dirty = gsp_tuli_body_1_set_text(ui, view.body[1]) != ESP_GSP_OK;
        app->rendered_second = now / 1000;
    }
}

static void run_effect(struct app_care *app, care_effect_t effect)
{
    switch (effect) {
    case CARE_EFFECT_START_VOICE:
        if (!app->platform.voice_start || !app->platform.voice_start(app->flow.mode)) {
            app->flow.voice = CARE_VOICE_UNAVAILABLE;
        }
        break;
    case CARE_EFFECT_STOP_VOICE:
        if (app->platform.voice_stop) {
            app->platform.voice_stop();
        }
        break;
    case CARE_EFFECT_START_EVIDENCE:
        if (!app->platform.evidence_preview || !app->platform.evidence_status ||
                !app->platform.evidence_preview(app->ui, GSP_TULI_BIND_CAMERA_FRAME,
                                               app->flow.profile == CARE_PATIENT_PROFILE &&
                                               !app->flow.evidence_label_review)) {
            app->flow.evidence = CARE_EVIDENCE_FAILED;
        }
        break;
    case CARE_EFFECT_LOCK_EVIDENCE:
        if (!app->platform.evidence_lock || !app->platform.evidence_lock()) {
            app->flow.evidence = CARE_EVIDENCE_FAILED;
        }
        break;
    case CARE_EFFECT_SEND_EVIDENCE:
        if (!app->platform.evidence_send || !app->platform.evidence_send()) {
            app->flow.evidence = CARE_EVIDENCE_FAILED;
            app->flow.evidence_send_failed = true;
        }
        break;
    case CARE_EFFECT_END_EVIDENCE:
    case CARE_EFFECT_END_EVIDENCE_AND_REVIEW_LABEL:
        if (app->platform.evidence_end) {
            app->platform.evidence_end();
        }
        if (effect == CARE_EFFECT_END_EVIDENCE_AND_REVIEW_LABEL && app->platform.insulin_label_prompt) {
            app->platform.insulin_label_prompt();
        }
        break;
    case CARE_EFFECT_NONE:
        break;
    }
}

static void handle_event(esp_gsp_handle_t ui, const esp_gsp_event_t *event, void *ctx)
{
    (void)ui;
    struct app_care *app = ctx;
    const uint64_t now = app->platform.now_ms();
    care_effect_t effect = CARE_EFFECT_NONE;
    if (gsp_tuli_event_is_talk(event)) {
        effect = care_home_select(&app->flow, 0);
    } else if (gsp_tuli_event_is_wound(event)) {
        effect = care_home_select(&app->flow, 1);
    } else if (gsp_tuli_event_is_reminders(event)) {
        effect = care_home_select(&app->flow, 2);
    } else if (gsp_tuli_event_is_patient_profile(event) || gsp_tuli_event_is_officer_profile(event)) {
        if (app->flow.page == CARE_HOME) {
            app->flow.profile = gsp_tuli_event_is_officer_profile(event) ? CARE_OFFICER_PROFILE : CARE_PATIENT_PROFILE;
        }
    } else if (gsp_tuli_event_is_back(event) || gsp_tuli_event_is_camera_back(event)) {
        effect = care_back(&app->flow);
    } else if (gsp_tuli_event_is_choose_0(event) || gsp_tuli_event_is_camera_primary(event)) {
        effect = care_select(&app->flow, 0, now);
    } else if (gsp_tuli_event_is_choose_1(event) || gsp_tuli_event_is_camera_secondary(event)) {
        effect = care_select(&app->flow, 1, now);
    } else if (gsp_tuli_event_is_choose_2(event)) {
        effect = care_select(&app->flow, 2, now);
    } else {
        return;
    }
    run_effect(app, effect);
    render(app, now);
}

esp_gsp_err_t app_care_create(esp_gsp_handle_t ui, const app_care_platform_t *platform,
                              app_care_handle_t *out_handle)
{
    if (!out_handle) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    *out_handle = NULL;
    if (!ui || !platform || !platform->now_ms) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    struct app_care *app = calloc(1, sizeof(*app));
    if (!app) {
        return ESP_GSP_ERR_NO_MEM;
    }
    app->ui = ui;
    app->platform = *platform;
    render(app, platform->now_ms());
    const esp_gsp_err_t err = esp_gsp_on_event(ui, handle_event, app);
    if (err != ESP_GSP_OK) {
        free(app);
        return err;
    }
    app->timer = esp_gsp_timer_create(ui, UI_POLL_MS, poll, app);
    if (!app->timer) {
        const esp_gsp_err_t unregister_err = esp_gsp_on_event(ui, NULL, NULL);
        if (unregister_err == ESP_GSP_OK) {
            free(app);
        } else {
            *out_handle = app;
        }
        return ESP_GSP_ERR_NO_MEM;
    }
    *out_handle = app;
    return ESP_GSP_OK;
}

esp_gsp_err_t app_care_destroy(app_care_handle_t *handle)
{
    if (!handle) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    struct app_care *app = *handle;
    if (!app) {
        return ESP_GSP_OK;
    }
    const esp_gsp_err_t unregister_err = esp_gsp_on_event(app->ui, NULL, NULL);
    if (unregister_err != ESP_GSP_OK) {
        return unregister_err;
    }
    if (app->timer) {
        const esp_gsp_err_t err = esp_gsp_timer_delete(app->ui, app->timer);
        if (err != ESP_GSP_OK) {
            return err;
        }
    }
    if (app->flow.page == CARE_EVIDENCE && app->platform.evidence_end) {
        app->platform.evidence_end();
    }
    free(app);
    *handle = NULL;
    return ESP_GSP_OK;
}
