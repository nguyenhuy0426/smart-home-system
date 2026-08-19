#include "keypad_input.h"
#include "pin_policy.h"
#include "access_status_link.h"

#include <assert.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Touch decoding                                                      */
/* ------------------------------------------------------------------ */

static void test_single_touch_requires_release(void)
{
    char key = '\0';
    assert(keypad_decode_touch(1U << 0, 0, &key) == KEYPAD_TOUCH_KEY_DOWN);
    assert(key == '1');
    /* A held key must not repeat. */
    assert(keypad_decode_touch(1U << 0, 1U << 0, &key) == KEYPAD_TOUCH_NONE);
    assert(keypad_decode_touch(0, 1U << 0, &key) == KEYPAD_TOUCH_RELEASE);

    /* Rolling from one electrode to the next is a new key-down. */
    assert(keypad_decode_touch(1U << 1, 1U << 0, &key) == KEYPAD_TOUCH_KEY_DOWN);
    assert(key == '2');
}

static void test_touch_map_covers_every_electrode(void)
{
    static const char expected[12] = {
        '1', '2', '3', '4', '5', '6', '7', '8', '9', '*', '0', '#',
    };
    for (unsigned electrode = 0; electrode < 12U; ++electrode) {
        char key = '\0';
        assert(keypad_decode_touch((uint16_t)(1U << electrode), 0, &key) ==
                KEYPAD_TOUCH_KEY_DOWN);
        assert(key == expected[electrode]);
    }
}

static void test_multi_electrode_burst_is_rejected(void)
{
    char key = '\0';
    /* Two electrodes rising together is a palm or a noise burst, not a key. */
    assert(keypad_decode_touch(0x003U, 0, &key) == KEYPAD_TOUCH_INVALID);
    assert(key == '\0');
    /* Electrodes above 11 are not wired and must never decode. */
    assert(keypad_decode_touch(1U << 12, 0, &key) == KEYPAD_TOUCH_NONE);
}

/* ------------------------------------------------------------------ */
/* *<digits># framing                                                  */
/* ------------------------------------------------------------------ */

static void test_frame_requires_star_prefix(void)
{
    keypad_session_t session;
    keypad_submission_t submission;
    keypad_session_init(&session);

    /* Digits before '*' never begin a frame: a stray touch cannot start
     * assembling a PIN. */
    assert(keypad_session_feed(&session, '1', 0, &submission) == KEYPAD_INPUT_IGNORED);
    assert(!session.active);
    assert(session.length == 0U);

    /* '#' with no open frame is equally inert. */
    assert(keypad_session_feed(&session, '#', 1, &submission) == KEYPAD_INPUT_IGNORED);
    assert(!session.active);
}

static void test_command_frame_round_trip(void)
{
    keypad_session_t session;
    keypad_submission_t submission;
    keypad_session_init(&session);

    assert(keypad_session_feed(&session, '*', 0, &submission) == KEYPAD_INPUT_STARTED);
    assert(keypad_session_feed(&session, '0', 10, &submission) == KEYPAD_INPUT_ACCEPTED);
    assert(keypad_session_feed(&session, '0', 20, &submission) == KEYPAD_INPUT_ACCEPTED);
    assert(keypad_session_feed(&session, '3', 30, &submission) == KEYPAD_INPUT_ACCEPTED);
    assert(keypad_session_feed(&session, '#', 40, &submission) == KEYPAD_INPUT_SUBMITTED);
    assert(submission.length == KEYPAD_COMMAND_TOKEN_DIGITS);
    assert(strcmp(submission.digits, "003") == 0);
    /* The buffer is wiped once the frame closes. */
    assert(!session.active);
    assert(session.length == 0U);
    assert(session.digits[0] == 0);
}

static void test_star_restarts_and_double_star_cancels(void)
{
    keypad_session_t session;
    keypad_submission_t submission;
    keypad_session_init(&session);

    assert(keypad_session_feed(&session, '*', 0, &submission) == KEYPAD_INPUT_STARTED);
    assert(keypad_session_feed(&session, '9', 10, &submission) == KEYPAD_INPUT_ACCEPTED);
    /* A mistyped frame is restarted by pressing '*' again. */
    assert(keypad_session_feed(&session, '*', 20, &submission) == KEYPAD_INPUT_STARTED);
    assert(session.active);
    assert(session.length == 0U);
    /* '*' on an open, empty frame is the explicit cancel. */
    assert(keypad_session_feed(&session, '*', 30, &submission) == KEYPAD_INPUT_CANCELLED);
    assert(!session.active);
}

static void test_empty_frame_is_cancelled_not_submitted(void)
{
    keypad_session_t session;
    keypad_submission_t submission;
    keypad_session_init(&session);

    assert(keypad_session_feed(&session, '*', 0, &submission) == KEYPAD_INPUT_STARTED);
    assert(keypad_session_feed(&session, '#', 10, &submission) == KEYPAD_INPUT_CANCELLED);
    assert(!session.active);
}

static void test_overflow_and_timeout(void)
{
    keypad_session_t session;
    keypad_submission_t submission;
    keypad_session_init(&session);

    assert(keypad_session_feed(&session, '*', 0, &submission) == KEYPAD_INPUT_STARTED);
    for (int i = 0; i < (int)KEYPAD_SUBMISSION_MAX_DIGITS; ++i) {
        assert(keypad_session_feed(&session, '0', 1 + i, &submission) ==
                KEYPAD_INPUT_ACCEPTED);
    }
    assert(keypad_session_feed(&session, '0', 100, &submission) == KEYPAD_INPUT_OVERFLOW);
    assert(!session.active);
    assert(session.digits[0] == 0);

    assert(keypad_session_feed(&session, '*', 1000, &submission) == KEYPAD_INPUT_STARTED);
    assert(keypad_session_feed(&session, '9', 1010, &submission) == KEYPAD_INPUT_ACCEPTED);
    assert(keypad_session_tick(&session, 1010 + KEYPAD_SESSION_TIMEOUT_MS - 1) ==
            KEYPAD_INPUT_IGNORED);
    assert(keypad_session_tick(&session, 1010 + KEYPAD_SESSION_TIMEOUT_MS) ==
            KEYPAD_INPUT_TIMED_OUT);
    assert(!session.active);
    assert(session.digits[0] == 0);
}

/* ------------------------------------------------------------------ */
/* Command / PIN policy                                                */
/* ------------------------------------------------------------------ */

static pin_policy_outcome_t submit(pin_policy_t *policy, const char *digits,
                                   bool master_present, int64_t now_ms)
{
    return pin_policy_submit(policy, digits, strlen(digits), master_present, now_ms);
}

static void test_door_pin_frame_is_routed_to_verification(void)
{
    pin_policy_t policy;
    pin_policy_init(&policy);

    pin_policy_outcome_t outcome = submit(&policy, "246813", true, 0);
    assert(outcome.action == PIN_ACTION_VERIFY_DOOR_PIN);
    assert(outcome.command == PIN_COMMAND_NONE);
    /* Verification is the caller's job; the policy stays idle. */
    assert(!pin_policy_is_active(&policy));
}

static void test_short_frames_are_never_pins(void)
{
    pin_policy_t policy;
    pin_policy_init(&policy);

    const char *const too_short[] = {"1", "12", "1234", "12345"};
    for (size_t i = 0; i < sizeof(too_short) / sizeof(too_short[0]); ++i) {
        pin_policy_outcome_t outcome = submit(&policy, too_short[i], true, 0);
        assert(outcome.action == PIN_ACTION_REJECTED);
        assert(!pin_policy_is_active(&policy));
    }
}

static void test_every_documented_command_token_is_recognised(void)
{
    static const struct {
        const char *token;
        pin_command_t command;
    } table[] = {
        {"000", PIN_COMMAND_ENROLL_RFID},
        {"001", PIN_COMMAND_ENROLL_FINGERPRINT},
        {"002", PIN_COMMAND_ENROLL_FACE},
        {"003", PIN_COMMAND_SET_DOOR_PIN},
        {"004", PIN_COMMAND_SET_MASTER_PIN},
        {"005", PIN_COMMAND_DELETE_CREDENTIAL},
        {"006", PIN_COMMAND_SET_VISITOR_PIN},
        {"007", PIN_COMMAND_TOGGLE_DOOR_PIN},
        {"008", PIN_COMMAND_HEALTH},
        {"009", PIN_COMMAND_FORCE_RELAY_OFF},
    };

    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
        pin_policy_t policy;
        pin_policy_init(&policy);
        pin_policy_outcome_t outcome = submit(&policy, table[i].token, true, 0);
        assert(outcome.action == PIN_ACTION_PROMPT_MASTER);
        assert(outcome.command == table[i].command);
        assert(pin_policy_is_active(&policy));
    }

    /* A three-digit frame outside the reserved block is not a command and is
     * not long enough to be a PIN. */
    pin_policy_t policy;
    pin_policy_init(&policy);
    assert(submit(&policy, "010", true, 0).action == PIN_ACTION_REJECTED);
    assert(submit(&policy, "999", true, 0).action == PIN_ACTION_REJECTED);
}

static void test_command_requires_master_pin(void)
{
    pin_policy_t policy;
    pin_policy_init(&policy);

    assert(submit(&policy, "009", true, 0).action == PIN_ACTION_PROMPT_MASTER);
    pin_policy_outcome_t outcome = submit(&policy, "13572468", true, 100);
    assert(outcome.action == PIN_ACTION_VERIFY_MASTER_PIN);
    assert(outcome.command == PIN_COMMAND_FORCE_RELAY_OFF);

    outcome = pin_policy_master_result(&policy, true, 200);
    assert(outcome.action == PIN_ACTION_EXECUTE);
    assert(outcome.command == PIN_COMMAND_FORCE_RELAY_OFF);
    assert(!pin_policy_is_active(&policy));
    assert(policy.command == PIN_COMMAND_NONE);
}

static void test_wrong_master_pin_aborts_the_command(void)
{
    pin_policy_t policy;
    pin_policy_init(&policy);

    assert(submit(&policy, "005", true, 0).action == PIN_ACTION_PROMPT_MASTER);
    assert(submit(&policy, "13572468", true, 100).action == PIN_ACTION_VERIFY_MASTER_PIN);
    pin_policy_outcome_t outcome = pin_policy_master_result(&policy, false, 200);
    assert(outcome.action == PIN_ACTION_REJECTED);
    assert(outcome.command == PIN_COMMAND_DELETE_CREDENTIAL);
    assert(!pin_policy_is_active(&policy));
}

static void test_new_pin_entered_twice(void)
{
    pin_policy_t policy;
    pin_policy_init(&policy);

    assert(submit(&policy, "003", true, 0).action == PIN_ACTION_PROMPT_MASTER);
    assert(submit(&policy, "13572468", true, 100).action == PIN_ACTION_VERIFY_MASTER_PIN);
    assert(pin_policy_master_result(&policy, true, 200).action == PIN_ACTION_PROMPT_NEW_PIN);
    assert(submit(&policy, "864297", true, 300).action == PIN_ACTION_PROMPT_CONFIRM_PIN);

    pin_policy_outcome_t outcome = submit(&policy, "864297", true, 400);
    assert(outcome.action == PIN_ACTION_COMMIT_NEW_PIN);
    assert(outcome.command == PIN_COMMAND_SET_DOOR_PIN);
    assert(outcome.secret_length == 6U);
    assert(memcmp(outcome.secret, "864297", 6) == 0);

    /* The caller clears the buffer once the verifier is written. */
    pin_policy_reset(&policy);
    assert(policy.pending[0] == 0);
    assert(policy.pending_length == 0U);
}

static void test_confirmation_mismatch_discards_the_secret(void)
{
    pin_policy_t policy;
    pin_policy_init(&policy);

    assert(submit(&policy, "006", true, 0).action == PIN_ACTION_PROMPT_MASTER);
    assert(submit(&policy, "13572468", true, 100).action == PIN_ACTION_VERIFY_MASTER_PIN);
    assert(pin_policy_master_result(&policy, true, 200).action == PIN_ACTION_PROMPT_NEW_PIN);
    assert(submit(&policy, "864297", true, 300).action == PIN_ACTION_PROMPT_CONFIRM_PIN);

    pin_policy_outcome_t outcome = submit(&policy, "864298", true, 400);
    assert(outcome.action == PIN_ACTION_MISMATCH);
    assert(outcome.command == PIN_COMMAND_SET_VISITOR_PIN);
    assert(outcome.secret == NULL);
    assert(policy.pending[0] == 0);
    assert(!pin_policy_is_active(&policy));
}

static void test_new_pin_length_rules(void)
{
    /* Master PINs are at least 8 digits; door and visitor PINs at least 6. */
    pin_policy_t policy;
    pin_policy_init(&policy);
    assert(submit(&policy, "004", true, 0).action == PIN_ACTION_PROMPT_MASTER);
    assert(submit(&policy, "13572468", true, 100).action == PIN_ACTION_VERIFY_MASTER_PIN);
    assert(pin_policy_master_result(&policy, true, 200).action == PIN_ACTION_PROMPT_NEW_PIN);
    pin_policy_outcome_t outcome = submit(&policy, "1234567", true, 300);
    assert(outcome.action == PIN_ACTION_REJECTED);
    assert(!pin_policy_is_active(&policy));

    pin_policy_init(&policy);
    assert(submit(&policy, "003", true, 0).action == PIN_ACTION_PROMPT_MASTER);
    assert(submit(&policy, "13572468", true, 100).action == PIN_ACTION_VERIFY_MASTER_PIN);
    assert(pin_policy_master_result(&policy, true, 200).action == PIN_ACTION_PROMPT_NEW_PIN);
    assert(submit(&policy, "12345", true, 300).action == PIN_ACTION_REJECTED);
}

static void test_first_run_bootstrap_only_opens_004(void)
{
    /* With no master verifier stored, every command except *004# fails closed. */
    static const char *const locked[] = {"000", "001", "002", "003", "005",
                                         "006", "007", "008", "009"};
    for (size_t i = 0; i < sizeof(locked) / sizeof(locked[0]); ++i) {
        pin_policy_t policy;
        pin_policy_init(&policy);
        pin_policy_outcome_t outcome = submit(&policy, locked[i], false, 0);
        assert(outcome.action == PIN_ACTION_LOCKED_OUT);
        assert(!pin_policy_is_active(&policy));
    }

    pin_policy_t policy;
    pin_policy_init(&policy);
    /* *004# goes straight to the new-PIN prompt: there is nothing to
     * authenticate against yet. */
    assert(submit(&policy, "004", false, 0).action == PIN_ACTION_PROMPT_NEW_PIN);
    assert(submit(&policy, "13572468", false, 100).action == PIN_ACTION_PROMPT_CONFIRM_PIN);
    pin_policy_outcome_t outcome = submit(&policy, "13572468", false, 200);
    assert(outcome.action == PIN_ACTION_COMMIT_NEW_PIN);
    assert(outcome.command == PIN_COMMAND_SET_MASTER_PIN);
    assert(outcome.secret_length == 8U);
    pin_policy_reset(&policy);
}

static void test_master_pin_cannot_be_replaced_without_the_old_one(void)
{
    /* Once a verifier exists the bootstrap path is gone for good. */
    pin_policy_t policy;
    pin_policy_init(&policy);
    pin_policy_outcome_t outcome = submit(&policy, "004", true, 0);
    assert(outcome.action == PIN_ACTION_PROMPT_MASTER);
    assert(submit(&policy, "13572468", true, 100).action == PIN_ACTION_VERIFY_MASTER_PIN);
    assert(pin_policy_master_result(&policy, false, 200).action == PIN_ACTION_REJECTED);
    assert(!pin_policy_is_active(&policy));
}

static void test_step_timeout_discards_pending_secret(void)
{
    pin_policy_t policy;
    pin_policy_init(&policy);

    assert(submit(&policy, "003", true, 0).action == PIN_ACTION_PROMPT_MASTER);
    assert(submit(&policy, "13572468", true, 100).action == PIN_ACTION_VERIFY_MASTER_PIN);
    assert(pin_policy_master_result(&policy, true, 200).action == PIN_ACTION_PROMPT_NEW_PIN);
    assert(submit(&policy, "864297", true, 300).action == PIN_ACTION_PROMPT_CONFIRM_PIN);

    pin_policy_outcome_t outcome = pin_policy_tick(&policy,
            300 + PIN_POLICY_STEP_TIMEOUT_MS + 1);
    assert(outcome.action == PIN_ACTION_TIMED_OUT);
    assert(policy.pending[0] == 0);
    assert(!pin_policy_is_active(&policy));

    /* A frame that arrives after the deadline expires the session instead of
     * being taken as the confirmation. */
    pin_policy_init(&policy);
    assert(submit(&policy, "003", true, 0).action == PIN_ACTION_PROMPT_MASTER);
    outcome = submit(&policy, "13572468", true, PIN_POLICY_STEP_TIMEOUT_MS + 1);
    assert(outcome.action == PIN_ACTION_TIMED_OUT);
    assert(!pin_policy_is_active(&policy));
}

static void test_cancel_clears_an_open_command(void)
{
    pin_policy_t policy;
    pin_policy_init(&policy);
    assert(pin_policy_cancel(&policy).action == PIN_ACTION_NONE);

    assert(submit(&policy, "007", true, 0).action == PIN_ACTION_PROMPT_MASTER);
    pin_policy_outcome_t outcome = pin_policy_cancel(&policy);
    assert(outcome.action == PIN_ACTION_CANCELLED);
    assert(outcome.command == PIN_COMMAND_TOGGLE_DOOR_PIN);
    assert(!pin_policy_is_active(&policy));
}

/* ------------------------------------------------------------------ */
/* Status link                                                         */
/* ------------------------------------------------------------------ */

static void test_access_status_link_payload_roundtrip(void)
{
    access_status_snapshot_t in = {
        .sequence = 10,
        .rfid_state = ACCESS_STATUS_MODULE_READY,
        .fingerprint_state = ACCESS_STATUS_MODULE_ACTIVE,
        .keypad_state = ACCESS_STATUS_MODULE_READY,
        .keypad_digits = 4,
        .last_event_kind = ACCESS_STATUS_EVENT_KEYPAD,
        .last_event_result = ACCESS_STATUS_RESULT_GRANTED,
        .uptime_s = 215,
        .flags = ACCESS_STATUS_FLAG_PROVISIONED | ACCESS_STATUS_FLAG_BLE_READY,
    };

    uint8_t payload[ACCESS_STATUS_LINK_PAYLOAD_LEN];
    size_t encoded = access_status_link_encode_payload(&in, payload, sizeof(payload));
    assert(encoded == ACCESS_STATUS_LINK_PAYLOAD_LEN);
    assert(payload[0] == ACCESS_STATUS_LINK_MAGIC);

    access_status_snapshot_t out;
    memset(&out, 0, sizeof(out));
    assert(access_status_link_decode_payload(payload, sizeof(payload), &out));
    assert(out.sequence == 10);
    assert(out.rfid_state == ACCESS_STATUS_MODULE_READY);
    assert(out.fingerprint_state == ACCESS_STATUS_MODULE_ACTIVE);
    assert(out.keypad_state == ACCESS_STATUS_MODULE_READY);
    assert(out.keypad_digits == 4);
    assert(out.last_event_kind == ACCESS_STATUS_EVENT_KEYPAD);
    assert(out.last_event_result == ACCESS_STATUS_RESULT_GRANTED);
    assert(out.uptime_s == 215);
    assert(out.flags == (ACCESS_STATUS_FLAG_PROVISIONED | ACCESS_STATUS_FLAG_BLE_READY));

    /* Corrupt payload must be rejected */
    payload[3] ^= 0xFF;
    assert(!access_status_link_decode_payload(payload, sizeof(payload), &out));
}

static void test_access_status_link_uptime_saturates(void)
{
    /* Byte +6 is one octet wide. Uptime must saturate rather than wrap, so a
     * panel never shows a node that has been up for hours as freshly booted. */
    access_status_snapshot_t in = {0};
    in.uptime_s = 60000;

    uint8_t payload[ACCESS_STATUS_LINK_PAYLOAD_LEN];
    assert(access_status_link_encode_payload(&in, payload, sizeof(payload)) ==
            ACCESS_STATUS_LINK_PAYLOAD_LEN);

    access_status_snapshot_t out;
    memset(&out, 0, sizeof(out));
    assert(access_status_link_decode_payload(payload, sizeof(payload), &out));
    assert(out.uptime_s == ACCESS_STATUS_LINK_UPTIME_MAX_S);
}

int main(void)
{
    test_single_touch_requires_release();
    test_touch_map_covers_every_electrode();
    test_multi_electrode_burst_is_rejected();

    test_frame_requires_star_prefix();
    test_command_frame_round_trip();
    test_star_restarts_and_double_star_cancels();
    test_empty_frame_is_cancelled_not_submitted();
    test_overflow_and_timeout();

    test_door_pin_frame_is_routed_to_verification();
    test_short_frames_are_never_pins();
    test_every_documented_command_token_is_recognised();
    test_command_requires_master_pin();
    test_wrong_master_pin_aborts_the_command();
    test_new_pin_entered_twice();
    test_confirmation_mismatch_discards_the_secret();
    test_new_pin_length_rules();
    test_first_run_bootstrap_only_opens_004();
    test_master_pin_cannot_be_replaced_without_the_old_one();
    test_step_timeout_discards_pending_secret();
    test_cancel_clears_an_open_command();

    test_access_status_link_payload_roundtrip();
    test_access_status_link_uptime_saturates();
    return 0;
}
