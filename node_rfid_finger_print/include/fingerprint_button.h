#ifndef FINGERPRINT_BUTTON_H
#define FINGERPRINT_BUTTON_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Pure debounced one-shot hold detector for the active-high fingerprint
 * enrollment button on GPIO5 (released 0 V, pressed ~3.3 V, no internal
 * pulls). Timing comes from caller-supplied microsecond timestamps
 * (esp_timer_get_time() on target) so the FSM is host-testable and never
 * busy-waits.
 */

#define FINGERPRINT_BUTTON_PRESS_DEBOUNCE_US   50000LL
#define FINGERPRINT_BUTTON_RELEASE_DEBOUNCE_US 75000LL
#define FINGERPRINT_BUTTON_HOLD_US             3000000LL

typedef struct {
    bool initialized;
    bool armed;
    bool fired;
    int stable_level;
    int observed_level;
    int64_t observed_since_us;
    int64_t pressed_since_us;
} fingerprint_button_t;

void fingerprint_button_init(fingerprint_button_t *button);

/*
 * Feed one raw GPIO sample. Returns true exactly once per completed
 * debounced 3000 ms hold; stays latched while held and rearms only after a
 * debounced release. A button held at boot never fires until it is first
 * released.
 */
bool fingerprint_button_poll(fingerprint_button_t *button, int raw_level,
                             int64_t now_us);

#endif
