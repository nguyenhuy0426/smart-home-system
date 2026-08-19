#include "pin_policy.h"

#include <string.h>

static void secure_clear(void *value, size_t length)
{
    volatile unsigned char *cursor = value;
    while (length-- > 0U) *cursor++ = 0U;
}

static pin_policy_outcome_t outcome_of(pin_action_t action,
                                       pin_command_t command)
{
    pin_policy_outcome_t outcome = {
        .action = action,
        .command = command,
        .secret = NULL,
        .secret_length = 0U,
    };
    return outcome;
}

void pin_policy_reset(pin_policy_t *policy)
{
    if (policy == NULL) return;
    secure_clear(policy->pending, sizeof(policy->pending));
    policy->pending_length = 0U;
    policy->state = PIN_POLICY_IDLE;
    policy->command = PIN_COMMAND_NONE;
    policy->deadline_ms = 0;
}

void pin_policy_init(pin_policy_t *policy)
{
    pin_policy_reset(policy);
}

bool pin_policy_is_active(const pin_policy_t *policy)
{
    return policy != NULL && policy->state != PIN_POLICY_IDLE;
}

const char *pin_command_name(pin_command_t command)
{
    switch (command) {
    case PIN_COMMAND_ENROLL_RFID:        return "000/enroll_rfid";
    case PIN_COMMAND_ENROLL_FINGERPRINT: return "001/enroll_fingerprint";
    case PIN_COMMAND_ENROLL_FACE:        return "002/enroll_face";
    case PIN_COMMAND_SET_DOOR_PIN:       return "003/set_door_pin";
    case PIN_COMMAND_SET_MASTER_PIN:     return "004/set_master_pin";
    case PIN_COMMAND_DELETE_CREDENTIAL:  return "005/delete_credential";
    case PIN_COMMAND_SET_VISITOR_PIN:    return "006/set_visitor_pin";
    case PIN_COMMAND_TOGGLE_DOOR_PIN:    return "007/toggle_door_pin";
    case PIN_COMMAND_HEALTH:             return "008/health";
    case PIN_COMMAND_FORCE_RELAY_OFF:    return "009/force_relay_off";
    default:                             return "none";
    }
}

/* Maps a three-digit reserved token to its command. Any other three-digit
 * token is not a command and is never treated as a PIN. */
static pin_command_t command_from_token(const char *digits)
{
    if (digits[0] != '0' || digits[1] != '0') return PIN_COMMAND_NONE;
    switch (digits[2]) {
    case '0': return PIN_COMMAND_ENROLL_RFID;
    case '1': return PIN_COMMAND_ENROLL_FINGERPRINT;
    case '2': return PIN_COMMAND_ENROLL_FACE;
    case '3': return PIN_COMMAND_SET_DOOR_PIN;
    case '4': return PIN_COMMAND_SET_MASTER_PIN;
    case '5': return PIN_COMMAND_DELETE_CREDENTIAL;
    case '6': return PIN_COMMAND_SET_VISITOR_PIN;
    case '7': return PIN_COMMAND_TOGGLE_DOOR_PIN;
    case '8': return PIN_COMMAND_HEALTH;
    case '9': return PIN_COMMAND_FORCE_RELAY_OFF;
    default:  return PIN_COMMAND_NONE;
    }
}

static bool command_requires_new_pin(pin_command_t command)
{
    return command == PIN_COMMAND_SET_DOOR_PIN ||
           command == PIN_COMMAND_SET_MASTER_PIN ||
           command == PIN_COMMAND_SET_VISITOR_PIN;
}

static bool new_pin_length_valid(pin_command_t command, size_t length)
{
    if (command == PIN_COMMAND_SET_MASTER_PIN) {
        return length >= PIN_POLICY_MASTER_MIN_DIGITS &&
               length <= PIN_POLICY_MASTER_MAX_DIGITS;
    }
    return length >= PIN_POLICY_DOOR_MIN_DIGITS &&
           length <= PIN_POLICY_DOOR_MAX_DIGITS;
}

static bool constant_time_equal(const char *a, const char *b, size_t length)
{
    unsigned char difference = 0;
    for (size_t i = 0; i < length; ++i) {
        difference |= (unsigned char)((unsigned char)a[i] ^ (unsigned char)b[i]);
    }
    return difference == 0;
}

static pin_policy_outcome_t enter_state(pin_policy_t *policy,
                                        pin_policy_state_t state,
                                        pin_action_t action, int64_t now_ms)
{
    policy->state = state;
    policy->deadline_ms = now_ms + PIN_POLICY_STEP_TIMEOUT_MS;
    return outcome_of(action, policy->command);
}

pin_policy_outcome_t pin_policy_submit(pin_policy_t *policy,
                                       const char *digits, size_t length,
                                       bool master_present, int64_t now_ms)
{
    if (policy == NULL || digits == NULL || length == 0U ||
            length > PIN_POLICY_MAX_DIGITS) {
        if (policy != NULL) pin_policy_reset(policy);
        return outcome_of(PIN_ACTION_REJECTED, PIN_COMMAND_NONE);
    }

    /* A frame that arrives after its step already expired must not be
     * evaluated against the previous command's expectations. */
    if (policy->state != PIN_POLICY_IDLE && now_ms > policy->deadline_ms) {
        pin_policy_reset(policy);
        return outcome_of(PIN_ACTION_TIMED_OUT, PIN_COMMAND_NONE);
    }

    switch (policy->state) {
    case PIN_POLICY_IDLE: {
        if (length == 3U) {
            pin_command_t command = command_from_token(digits);
            if (command == PIN_COMMAND_NONE) {
                return outcome_of(PIN_ACTION_REJECTED, PIN_COMMAND_NONE);
            }
            policy->command = command;
            if (!master_present) {
                /* First-run bootstrap: with no master verifier stored, the
                 * only reachable command is the one that creates it. Every
                 * other administrative action stays locked. */
                if (command != PIN_COMMAND_SET_MASTER_PIN) {
                    pin_policy_reset(policy);
                    return outcome_of(PIN_ACTION_LOCKED_OUT, command);
                }
                return enter_state(policy, PIN_POLICY_WAIT_NEW_PIN,
                        PIN_ACTION_PROMPT_NEW_PIN, now_ms);
            }
            return enter_state(policy, PIN_POLICY_WAIT_MASTER,
                    PIN_ACTION_PROMPT_MASTER, now_ms);
        }
        if (length >= PIN_POLICY_DOOR_MIN_DIGITS) {
            return outcome_of(PIN_ACTION_VERIFY_DOOR_PIN, PIN_COMMAND_NONE);
        }
        /* 1, 2, 4 and 5 digit frames are neither a command nor a PIN. */
        return outcome_of(PIN_ACTION_REJECTED, PIN_COMMAND_NONE);
    }

    case PIN_POLICY_WAIT_MASTER:
        /* The caller verifies against the stored verifier and reports back. */
        policy->deadline_ms = now_ms + PIN_POLICY_STEP_TIMEOUT_MS;
        return outcome_of(PIN_ACTION_VERIFY_MASTER_PIN, policy->command);

    case PIN_POLICY_WAIT_NEW_PIN: {
        if (!new_pin_length_valid(policy->command, length)) {
            pin_command_t command = policy->command;
            pin_policy_reset(policy);
            return outcome_of(PIN_ACTION_REJECTED, command);
        }
        memcpy(policy->pending, digits, length);
        policy->pending[length] = 0;
        policy->pending_length = length;
        return enter_state(policy, PIN_POLICY_WAIT_CONFIRM_PIN,
                PIN_ACTION_PROMPT_CONFIRM_PIN, now_ms);
    }

    case PIN_POLICY_WAIT_CONFIRM_PIN: {
        pin_command_t command = policy->command;
        bool matched = length == policy->pending_length &&
                constant_time_equal(policy->pending, digits, length);
        if (!matched) {
            pin_policy_reset(policy);
            return outcome_of(PIN_ACTION_MISMATCH, command);
        }
        /* The secret stays in policy->pending until the caller commits it and
         * calls pin_policy_reset(). */
        policy->state = PIN_POLICY_IDLE;
        policy->deadline_ms = 0;
        pin_policy_outcome_t outcome = outcome_of(PIN_ACTION_COMMIT_NEW_PIN,
                command);
        outcome.secret = policy->pending;
        outcome.secret_length = policy->pending_length;
        return outcome;
    }

    default:
        pin_policy_reset(policy);
        return outcome_of(PIN_ACTION_REJECTED, PIN_COMMAND_NONE);
    }
}

pin_policy_outcome_t pin_policy_master_result(pin_policy_t *policy,
                                              bool accepted, int64_t now_ms)
{
    if (policy == NULL) return outcome_of(PIN_ACTION_REJECTED, PIN_COMMAND_NONE);
    if (policy->state != PIN_POLICY_WAIT_MASTER) {
        pin_command_t command = policy->command;
        pin_policy_reset(policy);
        return outcome_of(PIN_ACTION_REJECTED, command);
    }

    pin_command_t command = policy->command;
    if (!accepted) {
        pin_policy_reset(policy);
        return outcome_of(PIN_ACTION_REJECTED, command);
    }

    if (command_requires_new_pin(command)) {
        return enter_state(policy, PIN_POLICY_WAIT_NEW_PIN,
                PIN_ACTION_PROMPT_NEW_PIN, now_ms);
    }

    pin_policy_reset(policy);
    return outcome_of(PIN_ACTION_EXECUTE, command);
}

pin_policy_outcome_t pin_policy_cancel(pin_policy_t *policy)
{
    if (policy == NULL) return outcome_of(PIN_ACTION_NONE, PIN_COMMAND_NONE);
    bool was_active = policy->state != PIN_POLICY_IDLE;
    pin_command_t command = policy->command;
    pin_policy_reset(policy);
    return outcome_of(was_active ? PIN_ACTION_CANCELLED : PIN_ACTION_NONE,
            command);
}

pin_policy_outcome_t pin_policy_tick(pin_policy_t *policy, int64_t now_ms)
{
    if (policy == NULL || policy->state == PIN_POLICY_IDLE) {
        return outcome_of(PIN_ACTION_NONE, PIN_COMMAND_NONE);
    }
    if (now_ms <= policy->deadline_ms) {
        return outcome_of(PIN_ACTION_NONE, policy->command);
    }
    pin_command_t command = policy->command;
    pin_policy_reset(policy);
    return outcome_of(PIN_ACTION_TIMED_OUT, command);
}
