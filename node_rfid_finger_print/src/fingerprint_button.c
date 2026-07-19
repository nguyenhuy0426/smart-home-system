#include "fingerprint_button.h"

#include <string.h>

/*
 * Pure debounced one-shot hold FSM for the GPIO5 fingerprint enrollment
 * button. All timing comes from caller-supplied monotonic microsecond
 * timestamps; the module never sleeps or busy-waits.
 */

void fingerprint_button_init(fingerprint_button_t *button)
{
    if (button == NULL) return;
    memset(button, 0, sizeof(*button));
}

bool fingerprint_button_poll(fingerprint_button_t *button, int raw_level,
                             int64_t now_us)
{
    if (button == NULL) return false;
    int level = raw_level != 0 ? 1 : 0;

    if (!button->initialized) {
        button->initialized = true;
        button->stable_level = level;
        button->observed_level = level;
        button->observed_since_us = now_us;
        /* A button already pressed at boot must not fire until it is first
         * released and the FSM arms. */
        button->armed = level == 0;
        return false;
    }

    if (level != button->observed_level) {
        button->observed_level = level;
        button->observed_since_us = now_us;
    }

    if (button->observed_level != button->stable_level) {
        int64_t debounce_us = button->observed_level == 1
                ? FINGERPRINT_BUTTON_PRESS_DEBOUNCE_US
                : FINGERPRINT_BUTTON_RELEASE_DEBOUNCE_US;
        if (now_us - button->observed_since_us >= debounce_us) {
            button->stable_level = button->observed_level;
            if (button->stable_level == 1) {
                /* Hold is measured from the press edge that survived the
                 * debounce, not from debounce completion. */
                button->pressed_since_us = button->observed_since_us;
            } else {
                button->armed = true;
                button->fired = false;
            }
        }
    }

    if (button->stable_level == 1 && button->armed && !button->fired &&
            now_us - button->pressed_since_us >= FINGERPRINT_BUTTON_HOLD_US) {
        button->fired = true;
        return true;
    }
    return false;
}
