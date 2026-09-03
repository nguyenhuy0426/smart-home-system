#include "relay_policy.h"

#include <stddef.h>

void relay_policy_init(relay_policy_t *policy, int64_t release_delay_us)
{
    if (policy == NULL) return;
    policy->mode = RELAY_POLICY_OFF;
    policy->release_requested_at_us = -1;
    policy->release_delay_us = release_delay_us > 0 ? release_delay_us : 1;
    policy->held_at_us = -1;
}

relay_policy_transition_t relay_policy_apply(
        relay_policy_t *policy, relay_policy_command_t command,
        int64_t requested_at_us)
{
    if (policy == NULL) return RELAY_POLICY_TRANSITION_NONE;
    switch (command) {
    case RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT:
        if (policy->mode == RELAY_POLICY_OFF) {
            policy->mode = RELAY_POLICY_HELD;
            policy->release_requested_at_us = -1;
            policy->held_at_us = requested_at_us;
            return RELAY_POLICY_TRANSITION_ON;
        }
        /* Re-HOLD while already HELD/pending must not refresh held_at_us:
         * repeated remote commands would otherwise extend the max-hold
         * deadline forever. */
        policy->mode = RELAY_POLICY_HELD;
        policy->release_requested_at_us = -1;
        return RELAY_POLICY_TRANSITION_NONE;
    case RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY:
        if (policy->mode == RELAY_POLICY_HELD) {
            policy->mode = RELAY_POLICY_RELEASE_PENDING;
            policy->release_requested_at_us = requested_at_us;
            policy->held_at_us = -1;
        }
        return RELAY_POLICY_TRANSITION_NONE;
    case RELAY_POLICY_COMMAND_FORCE_OFF:
    default:
        if (policy->mode == RELAY_POLICY_OFF) {
            policy->release_requested_at_us = -1;
            policy->held_at_us = -1;
            return RELAY_POLICY_TRANSITION_NONE;
        }
        policy->mode = RELAY_POLICY_OFF;
        policy->release_requested_at_us = -1;
        policy->held_at_us = -1;
        return RELAY_POLICY_TRANSITION_OFF;
    }
}

relay_policy_transition_t relay_policy_tick(
        relay_policy_t *policy, int64_t now_us)
{
    if (policy == NULL) return RELAY_POLICY_TRANSITION_NONE;
    if (policy->mode == RELAY_POLICY_HELD && policy->held_at_us >= 0 &&
            now_us >= policy->held_at_us) {
        /* Clock went backwards: the anchor is stale, so ignore rather than
         * compute a bogus elapsed time or disarm the deadline. */
        if (now_us - policy->held_at_us >= RELAY_POLICY_MAX_HOLD_US) {
            policy->mode = RELAY_POLICY_OFF;
            policy->held_at_us = -1;
            policy->release_requested_at_us = -1;
            return RELAY_POLICY_TRANSITION_OFF;
        }
    }
    if (policy->mode != RELAY_POLICY_RELEASE_PENDING ||
            policy->release_requested_at_us < 0 ||
            now_us < policy->release_requested_at_us ||
            now_us - policy->release_requested_at_us <
                    policy->release_delay_us) {
        return RELAY_POLICY_TRANSITION_NONE;
    }
    policy->mode = RELAY_POLICY_OFF;
    policy->release_requested_at_us = -1;
    return RELAY_POLICY_TRANSITION_OFF;
}

int64_t relay_policy_time_until_release_us(
        const relay_policy_t *policy, int64_t now_us)
{
    if (policy == NULL || policy->mode != RELAY_POLICY_RELEASE_PENDING ||
            policy->release_requested_at_us < 0) {
        return -1;
    }
    if (now_us < policy->release_requested_at_us) {
        return policy->release_delay_us;
    }
    int64_t elapsed_us = now_us - policy->release_requested_at_us;
    return elapsed_us >= policy->release_delay_us
            ? 0 : policy->release_delay_us - elapsed_us;
}
