#ifndef RFID_SESSION_H
#define RFID_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RFID_SESSION_MAX_UID_LENGTH 10U
#define RFID_SESSION_REMOVAL_DEBOUNCE_US 500000LL
#define RFID_SESSION_POST_REMOVAL_HOLD_US 5000000LL
#define RFID_SESSION_MAX_CONSECUTIVE_FAILURES 3U

typedef enum {
    RFID_SESSION_IDLE = 0,
    RFID_SESSION_DECISION_PENDING,
    RFID_SESSION_AUTHORIZED_PRESENT,
    RFID_SESSION_DENIED_PRESENT,
    RFID_SESSION_REMOVAL_DEBOUNCE,
    RFID_SESSION_POST_REMOVAL_HOLD,
    RFID_SESSION_RECOVERING,
} rfid_session_state_t;

typedef enum {
    RFID_SESSION_DECISION_AUTHORIZED = 0,
    RFID_SESSION_DECISION_DENIED,
    RFID_SESSION_DECISION_ENROLLMENT_HANDLED,
    RFID_SESSION_DECISION_CREDENTIAL_ERROR,
} rfid_session_decision_t;

typedef enum {
    RFID_SESSION_OUTCOME_NONE = 0,
    RFID_SESSION_OUTCOME_GRANTED,
    RFID_SESSION_OUTCOME_DENIED,
    RFID_SESSION_OUTCOME_SENSOR_ERROR,
} rfid_session_outcome_t;

typedef uint32_t rfid_session_actions_t;

#define RFID_SESSION_ACTION_NONE                    0U
#define RFID_SESSION_ACTION_PRESENTATION            (1U << 0)
#define RFID_SESSION_ACTION_HOLD_RELAY               (1U << 1)
#define RFID_SESSION_ACTION_RELEASE_RELAY_AFTER_HOLD (1U << 2)
#define RFID_SESSION_ACTION_FORCE_RELAY_OFF          (1U << 3)
#define RFID_SESSION_ACTION_OUTCOME_READY            (1U << 4)
#define RFID_SESSION_ACTION_SESSION_CLEARED          (1U << 5)
#define RFID_SESSION_ACTION_RECOVER_READER           (1U << 6)
#define RFID_SESSION_ACTION_ABNORMAL_REPLACEMENT     (1U << 7)

typedef struct {
    rfid_session_state_t state;
    rfid_session_state_t resume_state;
    rfid_session_outcome_t outcome;
    uint8_t uid[RFID_SESSION_MAX_UID_LENGTH];
    uint8_t uid_length;
    uint32_t presentation_id;
    uint32_t consecutive_failures;
    int64_t empty_since_us;
    int64_t post_removal_since_us;
} rfid_session_t;

void rfid_session_init(rfid_session_t *session);
const char *rfid_session_state_name(rfid_session_state_t state);
bool rfid_session_uid_valid(const uint8_t *uid, size_t uid_length);

rfid_session_actions_t rfid_session_observe_uid(
        rfid_session_t *session, const uint8_t *uid, size_t uid_length,
        int64_t now_us);
rfid_session_actions_t rfid_session_observe_no_card(
        rfid_session_t *session, int64_t now_us);
rfid_session_actions_t rfid_session_observe_error(
        rfid_session_t *session, int64_t now_us);
rfid_session_actions_t rfid_session_decide(
        rfid_session_t *session, uint32_t presentation_id,
        rfid_session_decision_t decision, int64_t now_us);
rfid_session_actions_t rfid_session_tick(
        rfid_session_t *session, int64_t now_us);
rfid_session_actions_t rfid_session_fail_safe(
        rfid_session_t *session, bool recover_reader, int64_t now_us);

#endif
