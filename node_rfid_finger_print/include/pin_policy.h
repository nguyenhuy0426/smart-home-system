#ifndef PIN_POLICY_H
#define PIN_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Pure administrative command / PIN entry state machine.
 *
 * It owns no hardware, no NVS, and no clock: the caller submits a completed
 * *<digits># frame and feeds back the result of the master-PIN verification,
 * so the whole command table is host-testable. Every secret still lives in the
 * caller's buffers and in pin_policy_t, which the caller must clear.
 *
 * Command table (design section 7). Each command is reached as *<token>#, and
 * every one of them requires the master PIN in its own following frame:
 *
 *   *000#  open one bounded RFID enrollment transaction
 *   *001#  start coverage-guided fingerprint enrollment
 *   *002#  authorize one face-enrollment session
 *   *003#  replace the door PIN (entered twice)
 *   *004#  replace the master PIN (entered twice)
 *   *005#  delete the next presented RFID or fingerprint credential
 *   *006#  create a single-use visitor PIN (entered twice)
 *   *007#  toggle door-PIN authorization without deleting its verifier
 *   *008#  show bounded local health and credential counts
 *   *009#  force the relay OFF and cancel pending unlock work
 */

#define PIN_POLICY_MAX_DIGITS 12U
#define PIN_POLICY_DOOR_MIN_DIGITS 6U
#define PIN_POLICY_DOOR_MAX_DIGITS 12U
#define PIN_POLICY_MASTER_MIN_DIGITS 8U
#define PIN_POLICY_MASTER_MAX_DIGITS 12U

/* An administrative step must be answered inside this window; otherwise the
 * command and every buffered secret are discarded. */
#define PIN_POLICY_STEP_TIMEOUT_MS 30000LL

typedef enum {
    PIN_COMMAND_NONE = 0,
    PIN_COMMAND_ENROLL_RFID,          /* 000 */
    PIN_COMMAND_ENROLL_FINGERPRINT,   /* 001 */
    PIN_COMMAND_ENROLL_FACE,          /* 002 */
    PIN_COMMAND_SET_DOOR_PIN,         /* 003 */
    PIN_COMMAND_SET_MASTER_PIN,       /* 004 */
    PIN_COMMAND_DELETE_CREDENTIAL,    /* 005 */
    PIN_COMMAND_SET_VISITOR_PIN,      /* 006 */
    PIN_COMMAND_TOGGLE_DOOR_PIN,      /* 007 */
    PIN_COMMAND_HEALTH,               /* 008 */
    PIN_COMMAND_FORCE_RELAY_OFF,      /* 009 */
} pin_command_t;

typedef enum {
    PIN_POLICY_IDLE = 0,
    PIN_POLICY_WAIT_MASTER,
    PIN_POLICY_WAIT_NEW_PIN,
    PIN_POLICY_WAIT_CONFIRM_PIN,
} pin_policy_state_t;

typedef enum {
    /* Nothing to do. */
    PIN_ACTION_NONE = 0,
    /* Caller must verify the frame against the door/visitor verifiers. */
    PIN_ACTION_VERIFY_DOOR_PIN,
    /* Caller must verify the frame against the master verifier, then call
     * pin_policy_master_result(). */
    PIN_ACTION_VERIFY_MASTER_PIN,
    /* A command token was accepted; the master PIN is now expected. */
    PIN_ACTION_PROMPT_MASTER,
    /* A new PIN is expected (first entry, then confirmation). */
    PIN_ACTION_PROMPT_NEW_PIN,
    PIN_ACTION_PROMPT_CONFIRM_PIN,
    /* Both entries matched: commit outcome.secret for outcome.command. */
    PIN_ACTION_COMMIT_NEW_PIN,
    /* Run a command that takes no secret argument. */
    PIN_ACTION_EXECUTE,
    /* Terminal negative results; the session is already reset. */
    PIN_ACTION_MISMATCH,
    PIN_ACTION_REJECTED,
    PIN_ACTION_LOCKED_OUT,
    PIN_ACTION_TIMED_OUT,
    PIN_ACTION_CANCELLED,
} pin_action_t;

typedef struct {
    pin_policy_state_t state;
    pin_command_t command;
    int64_t deadline_ms;
    size_t pending_length;
    char pending[PIN_POLICY_MAX_DIGITS + 1U];
} pin_policy_t;

typedef struct {
    pin_action_t action;
    pin_command_t command;
    /* Only set for PIN_ACTION_COMMIT_NEW_PIN; points into the policy buffer
     * and stays valid until the next policy call. */
    const char *secret;
    size_t secret_length;
} pin_policy_outcome_t;

void pin_policy_init(pin_policy_t *policy);
void pin_policy_reset(pin_policy_t *policy);
bool pin_policy_is_active(const pin_policy_t *policy);

/*
 * Feed one completed frame. master_present tells the policy whether a master
 * verifier exists: while it does not, the only accepted command is *004#,
 * which then runs as an unauthenticated first-run bootstrap. Every other
 * command fails closed with PIN_ACTION_LOCKED_OUT.
 */
pin_policy_outcome_t pin_policy_submit(pin_policy_t *policy,
                                       const char *digits, size_t length,
                                       bool master_present, int64_t now_ms);

/* Feed back the master-PIN verification result requested by
 * PIN_ACTION_VERIFY_MASTER_PIN. */
pin_policy_outcome_t pin_policy_master_result(pin_policy_t *policy,
                                              bool accepted, int64_t now_ms);

/* Discards a partially entered command; returns PIN_ACTION_CANCELLED when one
 * was in progress. */
pin_policy_outcome_t pin_policy_cancel(pin_policy_t *policy);

/* Expires a stalled administrative step. */
pin_policy_outcome_t pin_policy_tick(pin_policy_t *policy, int64_t now_ms);

const char *pin_command_name(pin_command_t command);

#endif /* PIN_POLICY_H */
