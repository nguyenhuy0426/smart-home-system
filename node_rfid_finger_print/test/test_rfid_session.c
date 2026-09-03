#include "relay_policy.h"
#include "rfid_session.h"

#include <assert.h>
#include <stdio.h>

static const uint8_t CARD_A[4] = {0x11, 0x22, 0x33, 0x44};
static const uint8_t CARD_B[4] = {0x55, 0x66, 0x77, 0x88};

typedef struct {
    rfid_session_t session;
    relay_policy_t relay;
    unsigned presentations;
    unsigned audits;
    unsigned grants;
    unsigned denials;
    unsigned sensor_errors;
    unsigned relay_on_transitions;
    unsigned relay_off_transitions;
    unsigned recoveries;
    unsigned abnormal_replacements;
} simulation_t;

static void simulation_init(simulation_t *simulation)
{
    *simulation = (simulation_t){0};
    rfid_session_init(&simulation->session);
    relay_policy_init(&simulation->relay,
            RFID_SESSION_POST_REMOVAL_HOLD_US);
}

static void count_transition(simulation_t *simulation,
                             relay_policy_transition_t transition)
{
    if (transition == RELAY_POLICY_TRANSITION_ON) {
        simulation->relay_on_transitions++;
    } else if (transition == RELAY_POLICY_TRANSITION_OFF) {
        simulation->relay_off_transitions++;
    }
}

static void apply_actions(simulation_t *simulation,
                          rfid_session_actions_t actions,
                          int64_t now_us)
{
    if ((actions & RFID_SESSION_ACTION_PRESENTATION) != 0U) {
        simulation->presentations++;
    }
    if ((actions & RFID_SESSION_ACTION_HOLD_RELAY) != 0U) {
        count_transition(simulation, relay_policy_apply(&simulation->relay,
                RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT, now_us));
    }
    if ((actions & RFID_SESSION_ACTION_RELEASE_RELAY_AFTER_HOLD) != 0U) {
        count_transition(simulation, relay_policy_apply(&simulation->relay,
                RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY, now_us));
    }
    if ((actions & RFID_SESSION_ACTION_FORCE_RELAY_OFF) != 0U) {
        count_transition(simulation, relay_policy_apply(&simulation->relay,
                RELAY_POLICY_COMMAND_FORCE_OFF, now_us));
    }
    if ((actions & RFID_SESSION_ACTION_OUTCOME_READY) != 0U) {
        simulation->audits++;
        if (simulation->session.outcome == RFID_SESSION_OUTCOME_GRANTED) {
            simulation->grants++;
        } else if (simulation->session.outcome == RFID_SESSION_OUTCOME_DENIED) {
            simulation->denials++;
        } else if (simulation->session.outcome ==
                RFID_SESSION_OUTCOME_SENSOR_ERROR) {
            simulation->sensor_errors++;
        }
    }
    if ((actions & RFID_SESSION_ACTION_RECOVER_READER) != 0U) {
        simulation->recoveries++;
    }
    if ((actions & RFID_SESSION_ACTION_ABNORMAL_REPLACEMENT) != 0U) {
        simulation->abnormal_replacements++;
    }
}

static void observe_uid(simulation_t *simulation, const uint8_t *uid,
                        size_t uid_length, int64_t now_us)
{
    apply_actions(simulation, rfid_session_observe_uid(&simulation->session,
            uid, uid_length, now_us), now_us);
}

static void observe_no_card(simulation_t *simulation, int64_t now_us)
{
    apply_actions(simulation, rfid_session_observe_no_card(
            &simulation->session, now_us), now_us);
}

static void observe_error(simulation_t *simulation, int64_t now_us)
{
    apply_actions(simulation, rfid_session_observe_error(
            &simulation->session, now_us), now_us);
}

static void decide(simulation_t *simulation,
                   rfid_session_decision_t decision, int64_t now_us)
{
    apply_actions(simulation, rfid_session_decide(&simulation->session,
            simulation->session.presentation_id, decision, now_us), now_us);
}

static void tick(simulation_t *simulation, int64_t now_us)
{
    apply_actions(simulation, rfid_session_tick(&simulation->session, now_us),
            now_us);
    count_transition(simulation,
            relay_policy_tick(&simulation->relay, now_us));
}

static void present_and_decide(simulation_t *simulation, const uint8_t *uid,
                               rfid_session_decision_t decision,
                               int64_t now_us)
{
    observe_uid(simulation, uid, 4U, now_us);
    decide(simulation, decision, now_us);
}

static void test_authorized_card_one_session_and_exact_timing(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    int64_t started_us = 1000000LL;
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_AUTHORIZED, started_us);
    assert(simulation.session.state == RFID_SESSION_AUTHORIZED_PRESENT);
    assert(simulation.relay.mode == RELAY_POLICY_HELD);
    assert(simulation.presentations == 1U);
    assert(simulation.audits == 1U && simulation.grants == 1U);
    assert(simulation.relay_on_transitions == 1U);
    assert(simulation.relay_off_transitions == 0U);

    for (unsigned sample = 1; sample <= 200U; sample++) {
        observe_uid(&simulation, CARD_A, sizeof(CARD_A),
                started_us + (int64_t)sample * 75000LL);
    }
    assert(simulation.session.state == RFID_SESSION_AUTHORIZED_PRESENT);
    assert(simulation.presentations == 1U && simulation.audits == 1U);
    assert(simulation.relay_on_transitions == 1U);
    assert(simulation.relay_off_transitions == 0U);

    int64_t empty_started_us = started_us + 16000000LL;
    observe_no_card(&simulation, empty_started_us);
    assert(simulation.session.state == RFID_SESSION_REMOVAL_DEBOUNCE);
    observe_no_card(&simulation, empty_started_us + 499000LL);
    assert(simulation.session.state == RFID_SESSION_REMOVAL_DEBOUNCE);
    assert(simulation.relay.mode == RELAY_POLICY_HELD);
    observe_no_card(&simulation, empty_started_us + 500000LL);
    assert(simulation.session.state == RFID_SESSION_POST_REMOVAL_HOLD);
    assert(simulation.relay.mode == RELAY_POLICY_RELEASE_PENDING);

    int64_t removal_confirmed_us = empty_started_us + 500000LL;
    tick(&simulation, removal_confirmed_us + 4999000LL);
    assert(simulation.session.state == RFID_SESSION_POST_REMOVAL_HOLD);
    assert(simulation.relay.mode == RELAY_POLICY_RELEASE_PENDING);
    assert(simulation.relay_off_transitions == 0U);
    tick(&simulation, removal_confirmed_us + 5000000LL);
    assert(simulation.session.state == RFID_SESSION_IDLE);
    assert(simulation.relay.mode == RELAY_POLICY_OFF);
    assert(simulation.relay_off_transitions == 1U);
    assert(simulation.presentations == 1U && simulation.audits == 1U);
}

static void test_denied_card_is_processed_once_and_never_unlocks(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    present_and_decide(&simulation, CARD_B,
            RFID_SESSION_DECISION_DENIED, 0);
    for (unsigned sample = 1; sample <= 200U; sample++) {
        observe_uid(&simulation, CARD_B, sizeof(CARD_B),
                (int64_t)sample * 75000LL);
    }
    assert(simulation.session.state == RFID_SESSION_DENIED_PRESENT);
    assert(simulation.presentations == 1U);
    assert(simulation.audits == 1U && simulation.denials == 1U);
    assert(simulation.relay_on_transitions == 0U);
    assert(simulation.relay_off_transitions == 0U);

    observe_no_card(&simulation, 16000000LL);
    observe_no_card(&simulation, 16499000LL);
    assert(simulation.session.state == RFID_SESSION_REMOVAL_DEBOUNCE);
    observe_no_card(&simulation, 16500000LL);
    assert(simulation.session.state == RFID_SESSION_IDLE);
    assert(simulation.relay.mode == RELAY_POLICY_OFF);
}

static void test_transient_no_card_and_errors_do_not_confirm_removal(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_AUTHORIZED, 0);
    observe_no_card(&simulation, 100000LL);
    observe_error(&simulation, 200000LL);
    observe_no_card(&simulation, 300000LL);
    observe_uid(&simulation, CARD_A, sizeof(CARD_A), 400000LL);
    observe_error(&simulation, 450000LL);
    assert(simulation.session.state == RFID_SESSION_AUTHORIZED_PRESENT);
    assert(simulation.relay.mode == RELAY_POLICY_HELD);
    assert(simulation.presentations == 1U && simulation.audits == 1U);
    assert(simulation.relay_off_transitions == 0U);
}

static void test_decision_during_removal_debounce_is_not_lost(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    observe_uid(&simulation, CARD_A, sizeof(CARD_A), 0);
    observe_no_card(&simulation, 50000LL);
    assert(simulation.session.state == RFID_SESSION_REMOVAL_DEBOUNCE);
    decide(&simulation, RFID_SESSION_DECISION_AUTHORIZED, 100000LL);
    assert(simulation.session.state == RFID_SESSION_REMOVAL_DEBOUNCE);
    assert(simulation.session.resume_state == RFID_SESSION_AUTHORIZED_PRESENT);
    assert(simulation.audits == 1U && simulation.grants == 1U);
    assert(simulation.relay.mode == RELAY_POLICY_HELD);
    observe_uid(&simulation, CARD_A, sizeof(CARD_A), 150000LL);
    assert(simulation.session.state == RFID_SESSION_AUTHORIZED_PRESENT);
    assert(simulation.presentations == 1U && simulation.audits == 1U);
}

static void test_499_ms_debounce_is_cancelled_by_same_uid(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_AUTHORIZED, 0);
    observe_no_card(&simulation, 1000000LL);
    observe_no_card(&simulation, 1499000LL);
    observe_uid(&simulation, CARD_A, sizeof(CARD_A), 1499001LL);
    assert(simulation.session.state == RFID_SESSION_AUTHORIZED_PRESENT);
    assert(simulation.relay.mode == RELAY_POLICY_HELD);
    assert(simulation.relay_off_transitions == 0U);
}

static void test_abnormal_uid_replacement_fails_off_until_empty_boundary(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_AUTHORIZED, 0);
    observe_no_card(&simulation, 100000LL);
    observe_uid(&simulation, CARD_B, sizeof(CARD_B), 200000LL);
    assert(simulation.session.state == RFID_SESSION_RECOVERING);
    assert(simulation.relay.mode == RELAY_POLICY_OFF);
    assert(simulation.abnormal_replacements == 1U);
    assert(simulation.relay_off_transitions == 1U);

    observe_uid(&simulation, CARD_B, sizeof(CARD_B), 300000LL);
    observe_no_card(&simulation, 400000LL);
    observe_no_card(&simulation, 899000LL);
    assert(simulation.session.state == RFID_SESSION_RECOVERING);
    observe_no_card(&simulation, 900000LL);
    assert(simulation.session.state == RFID_SESSION_IDLE);
    present_and_decide(&simulation, CARD_B,
            RFID_SESSION_DECISION_DENIED, 1000000LL);
    assert(simulation.presentations == 2U);
    assert(simulation.audits == 2U);
}

static void test_enrollment_isolated_until_removal_and_re_presentation(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_ENROLLMENT_HANDLED, 0);
    for (unsigned sample = 1; sample <= 20U; sample++) {
        observe_uid(&simulation, CARD_A, sizeof(CARD_A),
                (int64_t)sample * 100000LL);
    }
    assert(simulation.presentations == 1U);
    assert(simulation.audits == 0U);
    assert(simulation.relay_on_transitions == 0U);
    assert(simulation.session.state == RFID_SESSION_DENIED_PRESENT);

    observe_no_card(&simulation, 3000000LL);
    observe_no_card(&simulation, 3500000LL);
    assert(simulation.session.state == RFID_SESSION_IDLE);
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_AUTHORIZED, 3600000LL);
    assert(simulation.presentations == 2U);
    assert(simulation.audits == 1U && simulation.grants == 1U);
    assert(simulation.relay_on_transitions == 1U);
}

static void test_queue_overflow_fail_safe(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    observe_uid(&simulation, CARD_A, sizeof(CARD_A), 0);
    assert(simulation.session.state == RFID_SESSION_DECISION_PENDING);
    apply_actions(&simulation, rfid_session_fail_safe(&simulation.session,
            true, 1), 1);
    assert(simulation.session.state == RFID_SESSION_RECOVERING);
    assert(simulation.relay.mode == RELAY_POLICY_OFF);
    assert(simulation.recoveries == 1U);

    simulation_init(&simulation);
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_AUTHORIZED, 0);
    apply_actions(&simulation, rfid_session_fail_safe(&simulation.session,
            true, 1), 1);
    assert(simulation.relay.mode == RELAY_POLICY_OFF);
    assert(simulation.relay_on_transitions == 1U);
    assert(simulation.relay_off_transitions == 1U);
}

static void test_repeated_reader_failures_are_bounded_and_fail_off(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_AUTHORIZED, 0);
    observe_error(&simulation, 1000LL);
    observe_error(&simulation, 2000LL);
    assert(simulation.session.state == RFID_SESSION_AUTHORIZED_PRESENT);
    assert(simulation.relay.mode == RELAY_POLICY_HELD);
    observe_error(&simulation, 3000LL);
    assert(simulation.session.state == RFID_SESSION_RECOVERING);
    assert(simulation.relay.mode == RELAY_POLICY_OFF);
    assert(simulation.recoveries == 1U);
    assert(simulation.relay_off_transitions == 1U);

    observe_no_card(&simulation, 4000LL);
    observe_no_card(&simulation, 503999LL);
    assert(simulation.session.state == RFID_SESSION_RECOVERING);
    observe_no_card(&simulation, 504000LL);
    assert(simulation.session.state == RFID_SESSION_IDLE);
}

static void test_long_uptime_uses_64_bit_elapsed_time(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    const int64_t day_100_us = 100LL * 24LL * 60LL * 60LL * 1000000LL;
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_AUTHORIZED, day_100_us);
    observe_no_card(&simulation, day_100_us + 1000000LL);
    observe_no_card(&simulation, day_100_us + 1500000LL);
    assert(simulation.session.state == RFID_SESSION_POST_REMOVAL_HOLD);
    tick(&simulation, day_100_us + 6499999LL);
    assert(simulation.relay.mode == RELAY_POLICY_RELEASE_PENDING);
    tick(&simulation, day_100_us + 6500000LL);
    assert(simulation.session.state == RFID_SESSION_IDLE);
    assert(simulation.relay.mode == RELAY_POLICY_OFF);
}

static void test_invalid_uid_fails_off_and_recovers(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    const uint8_t zero_uid[4] = {0};
    observe_uid(&simulation, zero_uid, sizeof(zero_uid), 0);
    assert(simulation.session.state == RFID_SESSION_RECOVERING);
    assert(simulation.recoveries == 1U);
    assert(simulation.presentations == 0U);
}

static void test_relay_commands_are_idempotent(void)
{
    relay_policy_t policy;
    relay_policy_init(&policy, RFID_SESSION_POST_REMOVAL_HOLD_US);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT, 0) ==
            RELAY_POLICY_TRANSITION_ON);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT, 1) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY, 1000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY, 2000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(relay_policy_tick(&policy, 5000999LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(relay_policy_tick(&policy, 5001000LL) ==
            RELAY_POLICY_TRANSITION_OFF);
    assert(relay_policy_apply(&policy, RELAY_POLICY_COMMAND_FORCE_OFF,
            5001001LL) == RELAY_POLICY_TRANSITION_NONE);

    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT, 6000000LL) ==
            RELAY_POLICY_TRANSITION_ON);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY, 6001000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT, 6002000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(policy.mode == RELAY_POLICY_HELD);
    assert(relay_policy_tick(&policy, 12000000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(relay_policy_apply(&policy, RELAY_POLICY_COMMAND_FORCE_OFF,
            12000001LL) == RELAY_POLICY_TRANSITION_OFF);
}

static void test_errors_during_post_removal_hold_cannot_leave_relay_on(void)
{
    simulation_t simulation;
    simulation_init(&simulation);
    present_and_decide(&simulation, CARD_A,
            RFID_SESSION_DECISION_AUTHORIZED, 0);
    observe_no_card(&simulation, 1000000LL);
    observe_no_card(&simulation, 1500000LL);
    assert(simulation.relay.mode == RELAY_POLICY_RELEASE_PENDING);
    observe_error(&simulation, 1600000LL);
    observe_error(&simulation, 1700000LL);
    observe_error(&simulation, 1800000LL);
    assert(simulation.session.state == RFID_SESSION_RECOVERING);
    assert(simulation.relay.mode == RELAY_POLICY_OFF);
    assert(simulation.relay_off_transitions == 1U);
}

/*
 * Regression guard for the keypad door-PIN unlock: RELEASE_AFTER_DELAY is only
 * meaningful once the policy is HELD. Issued from OFF it must stay a no-op --
 * it never energizes the relay and never arms a deadline -- so any caller that
 * wants a timed pulse has to send HOLD first. main.c's door-PIN path used to
 * send the release alone and reported the door as opened while the GPIO never
 * moved.
 */
static void test_release_without_hold_never_energizes_relay(void)
{
    relay_policy_t policy;
    relay_policy_init(&policy, RFID_SESSION_POST_REMOVAL_HOLD_US);
    assert(policy.mode == RELAY_POLICY_OFF);

    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY, 1000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(policy.mode == RELAY_POLICY_OFF);

    /* No deadline was armed, so no later tick may turn anything on or off. */
    assert(relay_policy_tick(&policy,
            1000LL + RFID_SESSION_POST_REMOVAL_HOLD_US) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(relay_policy_tick(&policy, RELAY_POLICY_MAX_HOLD_US * 2) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(policy.mode == RELAY_POLICY_OFF);

    /* The pulse the unlock paths actually issue: HOLD, then release. */
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT, 2000LL) ==
            RELAY_POLICY_TRANSITION_ON);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY, 2000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(policy.mode == RELAY_POLICY_RELEASE_PENDING);
    assert(relay_policy_tick(&policy,
            2000LL + RFID_SESSION_POST_REMOVAL_HOLD_US) ==
            RELAY_POLICY_TRANSITION_OFF);
    assert(policy.mode == RELAY_POLICY_OFF);
}

static void test_remote_hold_without_release_is_bounded(void)
{
    relay_policy_t policy;
    relay_policy_init(&policy, RFID_SESSION_POST_REMOVAL_HOLD_US);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT, 0) ==
            RELAY_POLICY_TRANSITION_ON);
    assert(policy.mode == RELAY_POLICY_HELD);

    /* Just inside the cap: still HELD, and a release request at 29.9 s
     * still resolves through the normal delay path afterwards. */
    assert(relay_policy_tick(&policy,
            RELAY_POLICY_MAX_HOLD_US - 100000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(policy.mode == RELAY_POLICY_HELD);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY,
            RELAY_POLICY_MAX_HOLD_US - 100000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(policy.mode == RELAY_POLICY_RELEASE_PENDING);
    assert(relay_policy_tick(&policy,
            RELAY_POLICY_MAX_HOLD_US - 100000LL +
                    RFID_SESSION_POST_REMOVAL_HOLD_US) ==
            RELAY_POLICY_TRANSITION_OFF);
    assert(policy.mode == RELAY_POLICY_OFF);

    /* Exactly at the cap: a fresh policy with no release must be forced
     * OFF by the tick itself. */
    relay_policy_init(&policy, RFID_SESSION_POST_REMOVAL_HOLD_US);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT, 0) ==
            RELAY_POLICY_TRANSITION_ON);
    assert(relay_policy_tick(&policy, RELAY_POLICY_MAX_HOLD_US) ==
            RELAY_POLICY_TRANSITION_OFF);
    assert(policy.mode == RELAY_POLICY_OFF);

    /* After the cap fired, a stale RELEASE must not re-energize the
     * output, and a new HOLD starts a fresh deadline. */
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY,
            RELAY_POLICY_MAX_HOLD_US + 1000000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(policy.mode == RELAY_POLICY_OFF);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT,
            RELAY_POLICY_MAX_HOLD_US + 2000000LL) ==
            RELAY_POLICY_TRANSITION_ON);
    assert(policy.mode == RELAY_POLICY_HELD);
    assert(relay_policy_tick(&policy,
            RELAY_POLICY_MAX_HOLD_US + 2000000LL - 100000LL) ==
            RELAY_POLICY_TRANSITION_NONE);
    assert(relay_policy_tick(&policy,
            RELAY_POLICY_MAX_HOLD_US + 2000000LL +
                    RELAY_POLICY_MAX_HOLD_US) ==
            RELAY_POLICY_TRANSITION_OFF);
}

static void test_rehold_does_not_extend_deadline(void)
{
    relay_policy_t policy;
    relay_policy_init(&policy, RFID_SESSION_POST_REMOVAL_HOLD_US);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT, 0) ==
            RELAY_POLICY_TRANSITION_ON);
    assert(relay_policy_apply(&policy,
            RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT,
            20LL * 1000000LL) == RELAY_POLICY_TRANSITION_NONE);
    assert(policy.mode == RELAY_POLICY_HELD);
    assert(relay_policy_tick(&policy, 30LL * 1000000LL) ==
            RELAY_POLICY_TRANSITION_OFF);
    assert(policy.mode == RELAY_POLICY_OFF);
}

int main(void)
{
    test_authorized_card_one_session_and_exact_timing();
    test_denied_card_is_processed_once_and_never_unlocks();
    test_transient_no_card_and_errors_do_not_confirm_removal();
    test_decision_during_removal_debounce_is_not_lost();
    test_499_ms_debounce_is_cancelled_by_same_uid();
    test_abnormal_uid_replacement_fails_off_until_empty_boundary();
    test_enrollment_isolated_until_removal_and_re_presentation();
    test_queue_overflow_fail_safe();
    test_repeated_reader_failures_are_bounded_and_fail_off();
    test_long_uptime_uses_64_bit_elapsed_time();
    test_invalid_uid_fails_off_and_recovers();
    test_relay_commands_are_idempotent();
    test_remote_hold_without_release_is_bounded();
    test_release_without_hold_never_energizes_relay();
    test_rehold_does_not_extend_deadline();
    test_errors_during_post_removal_hold_cannot_leave_relay_on();
    puts("rfid_session_tests: all tests passed");
    return 0;
}
