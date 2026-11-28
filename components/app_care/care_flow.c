// SPDX-License-Identifier: Apache-2.0

#include "care_flow.h"

#include <stdio.h>

#define MINUTE_MS 60000ULL
#define SNOOZE_MINUTES 5
#define INSULIN_REVIEW_PAUSE_MS 3000ULL

static const char *const mode_names[] = {
    [CARE_ADULT] = "Older adult check-in",
    [CARE_CHILD] = "Child check-in",
    [CARE_SOOTHE] = "Soothe with a caregiver",
    [CARE_OFFICER] = "Officer discussion",
};

static const char *const reminder_names[] = {
    [CARE_WATER] = "Drink water",
    [CARE_DRESSING] = "Check dressing",
    [CARE_CHECK_IN] = "Check in with someone",
};

static const care_copy_t pages[CARE_PAGE_COUNT] = {
    [CARE_INSULIN_START] = {
        "INSULIN HELPER", {"Review your", "insulin label"},
        {"Have your label and written plan.", "The camera shows a preview here."},
        {"Show pen", "Reminders"},
    },
    [CARE_INSULIN_PAUSE] = {
        "INSULIN HELPER", {"Review your", "label and plan"},
        {"Take a moment to read both."},
    },
    [CARE_INSULIN_FINISH] = {
        "INSULIN HELPER", {"Follow your", "prescribed plan"},
        {"Ask your care team if unsure."},
        {"Done"},
    },
    [CARE_TALK] = {
        "PATIENT", {"Talk with Tuli"},
        {"Choose a check-in."},
        {"Older adult check-in", "Child check-in", "Soothe with a caregiver"},
    },
    [CARE_VOICE_CONSENT] = {
        "VOICE CHECK-IN", {"Talk with Tuli"},
        {"Tuli uses your mic during the call.", "Agora processes the audio."},
        {"Start voice", "Use touch"},
    },
    [CARE_VOICE_SESSION] = {
        "VOICE CHECK-IN", {"Connecting", "to Tuli"},
        {"Keep Tuli open while we connect."}, {"End call"},
    },
    [CARE_OFFICER_HANDOFF] = {
        "OFFICER", {"Review on", "the laptop"},
        {"Choose Import officer note.",
         "Review and save on laptop."},
        {"Go home"},
    },
    [CARE_ADULT_TOUCH] = {
        "OLDER ADULT CHECK-IN", {"How are you", "feeling today?"},
        {"Take your time. It's okay to skip."},
        {"Doing well", "Something feels off", "Skip for now"},
    },
    [CARE_CHILD_TOUCH] = {
        "CHILD CHECK-IN", {"How's your", "day going?"},
        {"You can pick what feels right."},
        {"Pretty good", "Sad or worried", "Something hurts"},
    },
    [CARE_FEELING_OK] = {
        "CHECK-IN", {"One small", "next step"},
        {"Would it help to take a break", "or get some water? You decide."},
        {"Set a water reminder", "I'm done"},
    },
    [CARE_ADULT_SUPPORT] = {
        "CHECK-IN", {"Ask someone", "to sit with you"},
        {"Tell someone nearby how you feel.",
         "If you need help right now, call",
         "local emergency services."},
        {"Go home"},
    },
    [CARE_CHILD_SUPPORT] = {
        "CHECK-IN", {"Find a trusted", "grown-up"},
        {"Tell them what hurts or worries you.",
         "You can show them this screen."},
        {"Go home"},
    },
    [CARE_WOUND_FIRST] = {
        "WOUND CHECK", {"Any urgent", "signs?"},
        {"Bleeding won't stop, a very deep",
         "cut, something stuck in it, or loss",
         "of feeling or movement?"},
        {"Yes", "No", "I'm not sure"},
    },
    [CARE_WOUND_DIABETES] = {
        "WOUND CHECK", {"Diabetes and", "a foot wound?"},
        {"Do you have diabetes and a new",
         "wound on your foot or toe?"},
        {"Yes", "No", "I'm not sure"},
    },
    [CARE_WOUND_DIABETIC_FOOT] = {
        "WOUND CHECK", {"Contact a clinic", "today"},
        {"Tell them you have diabetes and",
         "a new foot or toe wound."},
        {"Go home"}, true,
    },
    [CARE_WOUND_CHANGES] = {
        "WOUND CHECK", {"Any changes", "or a bite?"},
        {"Worsening pain, redness or swelling?",
         "Pus, fever, or feeling unwell?",
         "Was it a bite?"},
        {"Yes", "No", "I'm not sure"},
    },
    [CARE_WOUND_EMERGENCY] = {
        "WOUND CHECK", {"Get emergency", "help now"},
        {"Call local emergency services.",
         "If someone is nearby, ask them",
         "to help you make the call."},
        {"Go home"}, true,
    },
    [CARE_WOUND_TODAY] = {
        "WOUND CHECK", {"Get checked", "today"},
        {"Contact a clinic or urgent care.",
         "Tell them about the wound and",
         "what has changed."},
        {"Go home"}, true,
    },
    [CARE_WOUND_UNSURE] = {
        "WOUND CHECK", {"Ask for help", "checking it"},
        {"Contact a clinician for advice.",
         "If bleeding won't stop or the cut",
         "is very deep, get emergency help."},
        {"Go home"}, true,
    },
    [CARE_WOUND_FOLLOWUP] = {
        "WOUND CHECK", {"Check again", "later"},
        {"Follow your clinician's care plan.",
         "Get advice if the wound worsens",
         "or you're worried about it."},
        {"Set a dressing reminder", "Go home"},
    },
    [CARE_REMINDERS] = {
        "REMINDERS", {"What should I", "remind you about?"},
        {"Keep Tuli running for the alert."},
        {"Drink water", "Check dressing", "Check in with someone"},
    },
    [CARE_REMINDER_DELAY] = {
        "REMINDERS", {"Remind me in"},
        {NULL, "Keep Tuli running for the alert."},
        {"1 minute", "15 minutes", "1 hour"},
    },
    [CARE_REMINDER_ACTIVE] = {
        "REMINDERS", {"Reminder set"},
        {NULL, NULL, "Keep Tuli running for the alert."},
        {"Go home", "Change time", "Cancel reminder"},
    },
    [CARE_REMINDER_DUE] = {
        "REMINDER", {"It's time"},
        {NULL, "Take a moment when you're ready."},
        {"Done", "Snooze 5 minutes"}, false, true,
    },
};

const char *care_mode_name(care_mode_t mode)
{
    return mode_names[mode];
}

static void open_reminder(care_flow_t *flow, care_reminder_t type)
{
    flow->reminder_origin = flow->page;
    flow->selected = type;
    flow->page = flow->deadline[type] != 0 ? CARE_REMINDER_ACTIVE : CARE_REMINDER_DELAY;
}

static care_effect_t start_evidence(care_flow_t *flow)
{
    flow->page = CARE_EVIDENCE;
    flow->evidence = CARE_EVIDENCE_STARTING;
    flow->evidence_guide = CARE_FRAME_GUIDE_NONE;
    flow->evidence_send_failed = false;
    return CARE_EFFECT_START_EVIDENCE;
}

static care_effect_t finish_evidence(care_flow_t *flow, care_page_t page)
{
    flow->page = page;
    flow->evidence = CARE_EVIDENCE_IDLE;
    flow->evidence_guide = CARE_FRAME_GUIDE_NONE;
    flow->evidence_send_failed = false;
    flow->evidence_label_review = false;
    return CARE_EFFECT_END_EVIDENCE;
}

care_effect_t care_home_select(care_flow_t *flow, unsigned row)
{
    static const care_page_t actions[] = {CARE_TALK, CARE_EVIDENCE, CARE_INSULIN_START};
    if (flow->page != CARE_HOME) {
        return CARE_EFFECT_NONE;
    }
    if (flow->profile == CARE_OFFICER_PROFILE) {
        if (row == 0) {
            flow->mode = CARE_OFFICER;
            flow->page = CARE_VOICE_CONSENT;
        } else if (row == 1) {
            return start_evidence(flow);
        }
    } else if (row == 1) {
        return start_evidence(flow);
    } else if (row < sizeof(actions) / sizeof(actions[0])) {
        flow->page = actions[row];
    }
    return CARE_EFFECT_NONE;
}

care_effect_t care_back(care_flow_t *flow)
{
    switch (flow->page) {
    case CARE_VOICE_SESSION:
        flow->page = flow->mode == CARE_OFFICER && flow->voice == CARE_VOICE_LIVE
                         ? CARE_OFFICER_HANDOFF
                         : CARE_VOICE_CONSENT;
        flow->voice = CARE_VOICE_IDLE;
        return CARE_EFFECT_STOP_VOICE;
    case CARE_VOICE_CONSENT:
        flow->page = flow->mode == CARE_OFFICER ? CARE_HOME : CARE_TALK;
        break;
    case CARE_ADULT_TOUCH:
    case CARE_CHILD_TOUCH:
        flow->page = CARE_VOICE_CONSENT;
        break;
    case CARE_WOUND_DIABETES:
        flow->page = CARE_WOUND_FIRST;
        break;
    case CARE_WOUND_CHANGES:
        flow->page = CARE_WOUND_DIABETES;
        break;
    case CARE_REMINDER_DELAY:
        flow->page = flow->deadline[flow->selected] != 0
                     ? CARE_REMINDER_ACTIVE : flow->reminder_origin;
        break;
    case CARE_REMINDER_ACTIVE:
        flow->page = flow->reminder_origin;
        break;
    case CARE_REMINDER_DUE:
        break;
    case CARE_INSULIN_PAUSE:
    case CARE_INSULIN_FINISH:
        flow->insulin_review_until = 0;
        flow->page = CARE_INSULIN_START;
        break;
    case CARE_EVIDENCE:
        return finish_evidence(flow, flow->evidence_label_review ? CARE_INSULIN_START : CARE_HOME);
    default:
        flow->page = CARE_HOME;
        break;
    }
    return CARE_EFFECT_NONE;
}

static care_effect_t select_voice(care_flow_t *flow, unsigned row)
{
    if (flow->page == CARE_VOICE_CONSENT) {
        if (row == 0) {
            flow->page = CARE_VOICE_SESSION;
            flow->voice = CARE_VOICE_CONNECTING;
            return CARE_EFFECT_START_VOICE;
        }
        flow->page = flow->mode == CARE_CHILD ? CARE_CHILD_TOUCH : CARE_ADULT_TOUCH;
        return CARE_EFFECT_NONE;
    }
    return care_back(flow);
}

static void select_timer(care_flow_t *flow, unsigned row, uint64_t now)
{
    static const unsigned minutes[] = {1, 15, 60};
    switch (flow->page) {
    case CARE_REMINDER_DELAY:
        flow->deadline[flow->selected] = now + minutes[row] * MINUTE_MS;
        flow->page = CARE_REMINDER_ACTIVE;
        break;
    case CARE_REMINDER_ACTIVE:
        if (row == 1) {
            flow->page = CARE_REMINDER_DELAY;
            break;
        }
        if (row == 2) {
            flow->deadline[flow->selected] = 0;
        }
        flow->page = row == 0 ? CARE_HOME : flow->reminder_origin;
        break;
    case CARE_REMINDER_DUE:
        flow->deadline[flow->due] = row == 0 ? 0 : now + SNOOZE_MINUTES * MINUTE_MS;
        flow->page = flow->interrupted_page;
        if (flow->page == CARE_REMINDER_ACTIVE && flow->deadline[flow->selected] == 0) {
            flow->page = flow->reminder_origin;
        }
        break;
    default:
        break;
    }
}

static care_effect_t select_label_preview(care_flow_t *flow, unsigned row, uint64_t now)
{
    if (flow->evidence == CARE_EVIDENCE_FAILED && row == 0) {
        return start_evidence(flow);
    }
    if ((flow->evidence == CARE_EVIDENCE_LIVE && row == 0) ||
        ((flow->evidence == CARE_EVIDENCE_STARTING || flow->evidence == CARE_EVIDENCE_FAILED) && row == 1)) {
        flow->insulin_review_until = now + INSULIN_REVIEW_PAUSE_MS;
        finish_evidence(flow, CARE_INSULIN_PAUSE);
        return CARE_EFFECT_END_EVIDENCE_AND_REVIEW_LABEL;
    }
    return CARE_EFFECT_NONE;
}

static care_effect_t select_evidence(care_flow_t *flow, unsigned row, uint64_t now)
{
    if (flow->evidence_label_review) {
        return select_label_preview(flow, row, now);
    }
    const bool patient = flow->profile == CARE_PATIENT_PROFILE;
    switch (flow->evidence) {
    case CARE_EVIDENCE_LIVE:
        if (row == 0) {
            flow->evidence = CARE_EVIDENCE_CAPTURING;
            return CARE_EFFECT_LOCK_EVIDENCE;
        }
        /* fall through */
    case CARE_EVIDENCE_STARTING:
    case CARE_EVIDENCE_CAPTURING:
        if (patient && row == 1) {
            return finish_evidence(flow, CARE_WOUND_FIRST);
        }
        break;
    case CARE_EVIDENCE_SAVED:
        if (row == 0) {
            return finish_evidence(flow, patient ? CARE_WOUND_FIRST : CARE_HOME);
        }
        break;
    case CARE_EVIDENCE_FAILED:
        if (row == 0) {
            if (flow->evidence_send_failed) {
                flow->evidence = CARE_EVIDENCE_SENDING;
                return CARE_EFFECT_SEND_EVIDENCE;
            }
            return start_evidence(flow);
        }
        if (row == 1 && patient) {
            return finish_evidence(flow, CARE_WOUND_FIRST);
        }
        if (row == 1 && flow->evidence_send_failed) {
            return start_evidence(flow);
        }
        break;
    default:
        break;
    }
    return CARE_EFFECT_NONE;
}

care_effect_t care_select(care_flow_t *flow, unsigned row, uint64_t now)
{
    if (flow->page == CARE_EVIDENCE) {
        return select_evidence(flow, row, now);
    }
    if (flow->page == CARE_HOME || row >= 3 || !pages[flow->page].action[row] ||
            (flow->page == CARE_VOICE_CONSENT && row == 1 &&
                (flow->mode == CARE_SOOTHE || flow->mode == CARE_OFFICER))) {
        return CARE_EFFECT_NONE;
    }

    switch (flow->page) {
    case CARE_TALK:
        flow->mode = (care_mode_t)row;
        flow->page = CARE_VOICE_CONSENT;
        break;
    case CARE_VOICE_CONSENT:
    case CARE_VOICE_SESSION:
        return select_voice(flow, row);
    case CARE_ADULT_TOUCH:
        flow->page = row == 0 ? CARE_FEELING_OK : row == 1 ? CARE_ADULT_SUPPORT : CARE_HOME;
        break;
    case CARE_CHILD_TOUCH:
        flow->page = row == 0 ? CARE_FEELING_OK : CARE_CHILD_SUPPORT;
        break;
    case CARE_FEELING_OK:
    case CARE_WOUND_FOLLOWUP:
        if (row == 0) {
            open_reminder(flow, flow->page == CARE_WOUND_FOLLOWUP ? CARE_DRESSING : CARE_WATER);
        } else {
            flow->page = CARE_HOME;
        }
        break;
    case CARE_WOUND_FIRST:
        flow->page = row == 0 ? CARE_WOUND_EMERGENCY : row == 1 ? CARE_WOUND_DIABETES : CARE_WOUND_UNSURE;
        break;
    case CARE_WOUND_DIABETES:
        flow->page = row == 0 ? CARE_WOUND_DIABETIC_FOOT : row == 1 ? CARE_WOUND_CHANGES : CARE_WOUND_UNSURE;
        break;
    case CARE_WOUND_CHANGES:
        flow->page = row == 0 ? CARE_WOUND_TODAY : row == 1 ? CARE_WOUND_FOLLOWUP : CARE_WOUND_UNSURE;
        break;
    case CARE_REMINDERS:
        open_reminder(flow, (care_reminder_t)row);
        break;
    case CARE_INSULIN_START:
        if (row == 0) {
            flow->evidence_label_review = true;
            return start_evidence(flow);
        }
        flow->page = CARE_REMINDERS;
        break;
    case CARE_REMINDER_DELAY:
    case CARE_REMINDER_ACTIVE:
    case CARE_REMINDER_DUE:
        select_timer(flow, row, now);
        break;
    default:
        flow->page = CARE_HOME;
        break;
    }
    return CARE_EFFECT_NONE;
}

bool care_advance_insulin_review(care_flow_t *flow, uint64_t now)
{
    if (flow->page != CARE_INSULIN_PAUSE || now < flow->insulin_review_until) {
        return false;
    }
    flow->insulin_review_until = 0;
    flow->page = CARE_INSULIN_FINISH;
    return true;
}

bool care_show_due(care_flow_t *flow, uint64_t now)
{
    if (flow->profile == CARE_OFFICER_PROFILE) {
        return false;
    }
    switch (flow->page) {
    case CARE_HOME:
    case CARE_REMINDERS:
    case CARE_REMINDER_ACTIVE:
        break;
    default:
        return false;
    }

    unsigned next = CARE_REMINDER_COUNT;
    for (unsigned i = 0; i < CARE_REMINDER_COUNT; ++i) {
        if (flow->deadline[i] != 0 && flow->deadline[i] <= now &&
                (next == CARE_REMINDER_COUNT || flow->deadline[i] < flow->deadline[next])) {
            next = i;
        }
    }
    if (next == CARE_REMINDER_COUNT) {
        return false;
    }
    flow->due = (care_reminder_t)next;
    flow->interrupted_page = flow->page;
    flow->page = CARE_REMINDER_DUE;
    return true;
}

static const char *evidence_live_hint(care_frame_guide_t guide)
{
    switch (guide) {
    case CARE_FRAME_GUIDE_ALIGN:
        return "Move closer. Photo goes to laptop.";
    case CARE_FRAME_GUIDE_DARK:
        return "Add light. Photo goes to laptop.";
    case CARE_FRAME_GUIDE_STEADY:
        return "Hold steady. Photo goes to laptop.";
    default:
        return "Photo goes to the laptop desk.";
    }
}

static care_copy_t label_preview_copy(const care_flow_t *flow)
{
    care_copy_t copy = {.section = "INSULIN HELPER"};
    switch (flow->evidence) {
    case CARE_EVIDENCE_STARTING:
        copy.body[0] = "Opening camera...";
        copy.action[1] = "Review without camera";
        break;
    case CARE_EVIDENCE_LIVE:
        copy.body[0] = "Keep the label in view.";
        if (flow->evidence_guide == CARE_FRAME_GUIDE_DARK) {
            copy.body[0] = "Add light so you can see the label.";
        } else if (flow->evidence_guide == CARE_FRAME_GUIDE_STEADY) {
            copy.body[0] = "Hold the pen steady.";
        } else if (flow->evidence_guide == CARE_FRAME_GUIDE_ALIGN) {
            copy.body[0] = "Center the pen in the preview.";
        }
        copy.action[0] = "Read label and plan";
        break;
    case CARE_EVIDENCE_FAILED:
        copy.body[0] = "Camera unavailable.";
        copy.action[0] = "Try camera again";
        copy.action[1] = "Review without camera";
        break;
    default:
        break;
    }
    return copy;
}

static care_copy_t evidence_copy(const care_flow_t *flow)
{
    if (flow->evidence_label_review) {
        return label_preview_copy(flow);
    }
    const bool patient = flow->profile == CARE_PATIENT_PROFILE;
    care_copy_t copy = {.section = patient ? "WOUND CAMERA" : "PATIENT CAMERA"};
    switch (flow->evidence) {
    case CARE_EVIDENCE_STARTING:
        copy.body[0] = "Opening camera...";
        copy.action[1] = patient ? "Checklist only" : NULL;
        break;
    case CARE_EVIDENCE_LIVE:
        copy.body[0] = evidence_live_hint(flow->evidence_guide);
        copy.action[0] = "Capture and send";
        copy.action[1] = patient ? "Checklist only" : NULL;
        break;
    case CARE_EVIDENCE_CAPTURING:
        copy.body[0] = "Hold steady.";
        copy.action[1] = patient ? "Checklist only" : NULL;
        break;
    case CARE_EVIDENCE_SENDING:
        copy.body[0] = "Sending to the laptop desk...";
        break;
    case CARE_EVIDENCE_SAVED:
        copy.body[0] = "Photo sent for review.";
        copy.action[0] = patient ? "Continue to checklist" : "Go home";
        break;
    case CARE_EVIDENCE_FAILED:
        copy.body[0] = flow->evidence_send_failed ? "Photo could not be sent." : "Camera unavailable.";
        copy.action[0] = flow->evidence_send_failed ? "Retry send" : "Try camera again";
        copy.action[1] = patient ? "Checklist only" : flow->evidence_send_failed ? "Retake" : NULL;
        break;
    default:
        break;
    }
    return copy;
}

care_copy_t care_get_copy(const care_flow_t *flow, uint64_t now, char *remaining, unsigned capacity)
{
    if (flow->page == CARE_EVIDENCE) {
        return evidence_copy(flow);
    }
    care_copy_t copy = pages[flow->page];
    if (flow->page == CARE_VOICE_CONSENT) {
        copy.section = care_mode_name(flow->mode);
        if (flow->mode == CARE_CHILD) {
            copy.body[0] = "Stay with a trusted grown-up.";
        }
        if (flow->mode == CARE_SOOTHE) {
            copy.body[0] = "Keep a caregiver with the baby.";
            copy.body[1] = "You can ask for a quiet voice.";
            copy.body[2] = "Agora processes the audio.";
            copy.action[1] = NULL;
        }
        if (flow->mode == CARE_OFFICER) {
            copy.title[0] = "Discuss a note";
            copy.body[0] = "Your speech goes to Agora.";
            copy.body[1] = "It's copied to a laptop draft.";
            copy.body[2] = "Review and save on laptop.";
            copy.action[1] = NULL;
        }
    }
    if (flow->page == CARE_VOICE_SESSION) {
        copy.section = care_mode_name(flow->mode);
        if (flow->voice == CARE_VOICE_LIVE) {
            copy.title[0] = flow->mode == CARE_OFFICER ? "Discuss a note" : "Talk with Tuli";
            copy.title[1] = NULL;
            copy.body[0] = flow->mode == CARE_SOOTHE ? "Caregiver, you can talk to Tuli." : "Tell me what's on your mind.";
            copy.body[1] = "You can interrupt any time.";
            if (flow->mode == CARE_OFFICER) {
                copy.body[0] = "What did you observe?";
                copy.body[1] = "Choose Import officer note on laptop.";
            }
        } else if (flow->voice == CARE_VOICE_UNAVAILABLE || flow->voice == CARE_VOICE_DISCONNECTED) {
            copy.title[0] = "Voice unavailable";
            copy.title[1] = NULL;
            copy.body[0] = "Check Wi-Fi and the agent setup.";
            copy.body[1] = "Return to choose another way.";
            copy.action[0] = "Back";
        }
    }
    if (flow->page == CARE_REMINDER_DELAY || flow->page == CARE_REMINDER_ACTIVE) {
        copy.body[0] = reminder_names[flow->selected];
    }
    if (flow->page == CARE_REMINDER_ACTIVE) {
        const uint64_t deadline = flow->deadline[flow->selected];
        const unsigned seconds = deadline > now ? (unsigned)((deadline - now + 999) / 1000) : 0;
        snprintf(remaining, capacity, "In %u:%02u", seconds / 60, seconds % 60);
        copy.body[1] = remaining;
    }
    if (flow->page == CARE_REMINDER_DUE) {
        copy.body[0] = reminder_names[flow->due];
    }
    return copy;
}
