#include "rfid_session.h"

#include <string.h>

static bool elapsed_at_least(int64_t now_us, int64_t since_us,
                             int64_t duration_us)
{
    return since_us >= 0 && now_us >= since_us &&
            now_us - since_us >= duration_us;
}

static bool uid_is_same(const rfid_session_t *session,
                        const uint8_t *uid, size_t uid_length)
{
    return session->uid_length == uid_length &&
            memcmp(session->uid, uid, uid_length) == 0;
}

static void clear_latched_session(rfid_session_t *session)
{
    memset(session->uid, 0, sizeof(session->uid));
    session->uid_length = 0;
    session->resume_state = RFID_SESSION_IDLE;
    session->outcome = RFID_SESSION_OUTCOME_NONE;
    session->consecutive_failures = 0;
    session->empty_since_us = -1;
    session->post_removal_since_us = -1;
}

void rfid_session_init(rfid_session_t *session)
{
    if (session == NULL) return;
    memset(session, 0, sizeof(*session));
    session->state = RFID_SESSION_IDLE;
    session->resume_state = RFID_SESSION_IDLE;
    session->empty_since_us = -1;
    session->post_removal_since_us = -1;
}

const char *rfid_session_state_name(rfid_session_state_t state)
{
    switch (state) {
    case RFID_SESSION_IDLE: return "IDLE";
    case RFID_SESSION_DECISION_PENDING: return "DECISION_PENDING";
    case RFID_SESSION_AUTHORIZED_PRESENT: return "AUTHORIZED_PRESENT";
    case RFID_SESSION_DENIED_PRESENT: return "DENIED_PRESENT";
    case RFID_SESSION_REMOVAL_DEBOUNCE: return "REMOVAL_DEBOUNCE";
    case RFID_SESSION_POST_REMOVAL_HOLD: return "POST_REMOVAL_HOLD";
    case RFID_SESSION_RECOVERING: return "RECOVERING";
    default: return "UNKNOWN";
    }
}

bool rfid_session_uid_valid(const uint8_t *uid, size_t uid_length)
{
    if (uid == NULL || (uid_length != 4U && uid_length != 7U &&
            uid_length != 10U)) {
        return false;
    }
    uint8_t aggregate = 0;
    for (size_t index = 0; index < uid_length; index++) aggregate |= uid[index];
    return aggregate != 0;
}

rfid_session_actions_t rfid_session_fail_safe(
        rfid_session_t *session, bool recover_reader, int64_t now_us)
{
    if (session == NULL) return RFID_SESSION_ACTION_FORCE_RELAY_OFF;
    clear_latched_session(session);
    session->state = RFID_SESSION_RECOVERING;
    session->empty_since_us = -1;
    (void)now_us;
    return RFID_SESSION_ACTION_FORCE_RELAY_OFF |
            (recover_reader ? RFID_SESSION_ACTION_RECOVER_READER : 0U);
}

rfid_session_actions_t rfid_session_observe_uid(
        rfid_session_t *session, const uint8_t *uid, size_t uid_length,
        int64_t now_us)
{
    if (session == NULL || !rfid_session_uid_valid(uid, uid_length)) {
        return rfid_session_fail_safe(session, true, now_us);
    }
    session->consecutive_failures = 0;

    if (session->state == RFID_SESSION_IDLE) {
        memcpy(session->uid, uid, uid_length);
        session->uid_length = (uint8_t)uid_length;
        session->presentation_id++;
        if (session->presentation_id == 0U) session->presentation_id = 1U;
        session->outcome = RFID_SESSION_OUTCOME_NONE;
        session->state = RFID_SESSION_DECISION_PENDING;
        return RFID_SESSION_ACTION_PRESENTATION;
    }

    if (session->state == RFID_SESSION_RECOVERING) {
        session->empty_since_us = -1;
        return RFID_SESSION_ACTION_NONE;
    }

    if (session->state == RFID_SESSION_POST_REMOVAL_HOLD) {
        return RFID_SESSION_ACTION_NONE;
    }

    if (uid_is_same(session, uid, uid_length)) {
        if (session->state == RFID_SESSION_REMOVAL_DEBOUNCE) {
            session->state = session->resume_state;
            session->resume_state = RFID_SESSION_IDLE;
            session->empty_since_us = -1;
        }
        return RFID_SESSION_ACTION_NONE;
    }

    clear_latched_session(session);
    session->state = RFID_SESSION_RECOVERING;
    session->empty_since_us = -1;
    return RFID_SESSION_ACTION_FORCE_RELAY_OFF |
            RFID_SESSION_ACTION_ABNORMAL_REPLACEMENT;
}

rfid_session_actions_t rfid_session_observe_no_card(
        rfid_session_t *session, int64_t now_us)
{
    if (session == NULL) return RFID_SESSION_ACTION_FORCE_RELAY_OFF;
    session->consecutive_failures = 0;

    if (session->state == RFID_SESSION_IDLE ||
            session->state == RFID_SESSION_POST_REMOVAL_HOLD) {
        return RFID_SESSION_ACTION_NONE;
    }

    if (session->state == RFID_SESSION_RECOVERING) {
        if (session->empty_since_us < 0) {
            session->empty_since_us = now_us;
            return RFID_SESSION_ACTION_NONE;
        }
        if (!elapsed_at_least(now_us, session->empty_since_us,
                RFID_SESSION_REMOVAL_DEBOUNCE_US)) {
            return RFID_SESSION_ACTION_NONE;
        }
        clear_latched_session(session);
        session->state = RFID_SESSION_IDLE;
        return RFID_SESSION_ACTION_SESSION_CLEARED;
    }

    if (session->state != RFID_SESSION_REMOVAL_DEBOUNCE) {
        session->resume_state = session->state;
        session->state = RFID_SESSION_REMOVAL_DEBOUNCE;
        session->empty_since_us = now_us;
        return RFID_SESSION_ACTION_NONE;
    }

    if (session->empty_since_us < 0) {
        session->empty_since_us = now_us;
        return RFID_SESSION_ACTION_NONE;
    }
    if (!elapsed_at_least(now_us, session->empty_since_us,
            RFID_SESSION_REMOVAL_DEBOUNCE_US)) {
        return RFID_SESSION_ACTION_NONE;
    }

    if (session->resume_state == RFID_SESSION_AUTHORIZED_PRESENT) {
        session->state = RFID_SESSION_POST_REMOVAL_HOLD;
        session->post_removal_since_us = now_us;
        session->empty_since_us = -1;
        session->resume_state = RFID_SESSION_IDLE;
        return RFID_SESSION_ACTION_RELEASE_RELAY_AFTER_HOLD;
    }

    bool decision_was_pending =
            session->resume_state == RFID_SESSION_DECISION_PENDING;
    clear_latched_session(session);
    session->state = RFID_SESSION_IDLE;
    return RFID_SESSION_ACTION_SESSION_CLEARED |
            (decision_was_pending ? RFID_SESSION_ACTION_FORCE_RELAY_OFF : 0U);
}

rfid_session_actions_t rfid_session_observe_error(
        rfid_session_t *session, int64_t now_us)
{
    if (session == NULL) return RFID_SESSION_ACTION_FORCE_RELAY_OFF;
    if (session->state == RFID_SESSION_REMOVAL_DEBOUNCE ||
            session->state == RFID_SESSION_RECOVERING) {
        session->empty_since_us = -1;
    }
    session->consecutive_failures++;
    if (session->consecutive_failures <
            RFID_SESSION_MAX_CONSECUTIVE_FAILURES) {
        return RFID_SESSION_ACTION_NONE;
    }
    return rfid_session_fail_safe(session, true, now_us);
}

rfid_session_actions_t rfid_session_decide(
        rfid_session_t *session, uint32_t presentation_id,
        rfid_session_decision_t decision, int64_t now_us)
{
    (void)now_us;
    if (session == NULL ||
            (session->state != RFID_SESSION_DECISION_PENDING &&
             !(session->state == RFID_SESSION_REMOVAL_DEBOUNCE &&
               session->resume_state == RFID_SESSION_DECISION_PENDING)) ||
            presentation_id == 0U ||
            presentation_id != session->presentation_id) {
        return RFID_SESSION_ACTION_NONE;
    }

    bool removal_debounce_active =
            session->state == RFID_SESSION_REMOVAL_DEBOUNCE;

    switch (decision) {
    case RFID_SESSION_DECISION_AUTHORIZED:
        if (removal_debounce_active) {
            session->resume_state = RFID_SESSION_AUTHORIZED_PRESENT;
        } else {
            session->state = RFID_SESSION_AUTHORIZED_PRESENT;
        }
        session->outcome = RFID_SESSION_OUTCOME_GRANTED;
        return RFID_SESSION_ACTION_HOLD_RELAY |
                RFID_SESSION_ACTION_OUTCOME_READY;
    case RFID_SESSION_DECISION_DENIED:
        if (removal_debounce_active) {
            session->resume_state = RFID_SESSION_DENIED_PRESENT;
        } else {
            session->state = RFID_SESSION_DENIED_PRESENT;
        }
        session->outcome = RFID_SESSION_OUTCOME_DENIED;
        return RFID_SESSION_ACTION_FORCE_RELAY_OFF |
                RFID_SESSION_ACTION_OUTCOME_READY;
    case RFID_SESSION_DECISION_ENROLLMENT_HANDLED:
        if (removal_debounce_active) {
            session->resume_state = RFID_SESSION_DENIED_PRESENT;
        } else {
            session->state = RFID_SESSION_DENIED_PRESENT;
        }
        session->outcome = RFID_SESSION_OUTCOME_NONE;
        return RFID_SESSION_ACTION_FORCE_RELAY_OFF;
    case RFID_SESSION_DECISION_CREDENTIAL_ERROR:
    default:
        if (removal_debounce_active) {
            session->resume_state = RFID_SESSION_DENIED_PRESENT;
        } else {
            session->state = RFID_SESSION_DENIED_PRESENT;
        }
        session->outcome = RFID_SESSION_OUTCOME_SENSOR_ERROR;
        return RFID_SESSION_ACTION_FORCE_RELAY_OFF |
                RFID_SESSION_ACTION_OUTCOME_READY;
    }
}

rfid_session_actions_t rfid_session_tick(
        rfid_session_t *session, int64_t now_us)
{
    if (session == NULL || session->state != RFID_SESSION_POST_REMOVAL_HOLD ||
            !elapsed_at_least(now_us, session->post_removal_since_us,
                    RFID_SESSION_POST_REMOVAL_HOLD_US)) {
        return RFID_SESSION_ACTION_NONE;
    }
    clear_latched_session(session);
    session->state = RFID_SESSION_IDLE;
    return RFID_SESSION_ACTION_SESSION_CLEARED;
}
