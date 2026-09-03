#include "pairing_button.h"

#include <string.h>

/*
 * One-shot long-press FSM for the active-low BOOT button. All timing comes
 * from caller-supplied monotonic millisecond timestamps; the module never
 * sleeps or busy-waits.
 */

void pairing_button_init(pairing_button_t *button)
{
    if (button == NULL) return;
    memset(button, 0, sizeof(*button));
}

bool pairing_button_poll(pairing_button_t *button, bool pressed, int64_t now_ms)
{
    if (button == NULL) return false;

    if (!button->initialized) {
        button->initialized = true;
        button->pressed = pressed;
        button->pressed_since_ms = now_ms;
        /* A button already held at the first sample must not fire until it has
         * been released once, so a stuck BOOT pin cannot open pairing windows. */
        button->armed = !pressed;
        return false;
    }

    if (pressed != button->pressed) {
        button->pressed = pressed;
        button->pressed_since_ms = now_ms;
        if (!pressed) {
            button->armed = true;
            button->fired = false;
        }
    }

    if (button->pressed && button->armed && !button->fired &&
            now_ms - button->pressed_since_ms >= PAIRING_BUTTON_HOLD_MS) {
        button->fired = true;
        return true;
    }
    return false;
}
