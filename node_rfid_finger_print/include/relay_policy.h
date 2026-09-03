#ifndef RELAY_POLICY_H
#define RELAY_POLICY_H

#include <stdint.h>

typedef enum {
    RELAY_POLICY_OFF = 0,
    RELAY_POLICY_HELD,
    RELAY_POLICY_RELEASE_PENDING,
} relay_policy_mode_t;

typedef enum {
    RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT = 0,
    RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY,
    RELAY_POLICY_COMMAND_FORCE_OFF,
} relay_policy_command_t;

typedef enum {
    RELAY_POLICY_TRANSITION_NONE = 0,
    RELAY_POLICY_TRANSITION_ON,
    RELAY_POLICY_TRANSITION_OFF,
} relay_policy_transition_t;

/* Remote callers of HOLD cannot guarantee a release (there is no card to
 * remove), so HELD is hard-bounded by this absolute cap. The normal RFID
 * card-present flow ends well inside the bound, so a cap that fires is a
 * safety net, not the expected path. */
#define RELAY_POLICY_MAX_HOLD_US (30LL * 1000000LL)

typedef struct {
    relay_policy_mode_t mode;
    int64_t release_requested_at_us;
    int64_t release_delay_us;
    /* Timestamp of the OFF->HELD transition anchoring the max-hold cap;
     * -1 when no deadline is armed. */
    int64_t held_at_us;
} relay_policy_t;

void relay_policy_init(relay_policy_t *policy, int64_t release_delay_us);
relay_policy_transition_t relay_policy_apply(
        relay_policy_t *policy, relay_policy_command_t command,
        int64_t requested_at_us);
relay_policy_transition_t relay_policy_tick(
        relay_policy_t *policy, int64_t now_us);
int64_t relay_policy_time_until_release_us(
        const relay_policy_t *policy, int64_t now_us);

#endif
