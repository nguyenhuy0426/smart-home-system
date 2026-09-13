#ifndef PAIRING_BUTTON_H
#define PAIRING_BUTTON_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Pure one-shot long-press detector for the active-low BOOT button (GPIO0,
 * internal pull-up: released = 1, pressed = 0). Holding the button for
 * PAIRING_BUTTON_HOLD_MS starts a QR pairing session.
 *
 * Timing comes from caller-supplied monotonic millisecond timestamps
 * (esp_timer_get_time() / 1000 on target) so the FSM is host-testable and
 * never busy-waits. No explicit debounce: the caller polls on the order of
 * 100 ms, which is far longer than contact bounce, and the multi-second
 * threshold makes a stray sample irrelevant.
 */

#define PAIRING_BUTTON_HOLD_MS 5000

typedef struct {
    bool initialized;
    bool armed;   /* set once the button has been observed released */
    bool fired;   /* one-shot latch for the current hold */
    bool pressed;
    int64_t pressed_since_ms;
} pairing_button_t;

void pairing_button_init(pairing_button_t *button);

/*
 * Feed one sample. Returns true exactly once per completed hold of
 * PAIRING_BUTTON_HOLD_MS or longer, and re-arms only after a release. A
 * button already held at the first sample never fires until it is released,
 * so a stuck or boot-held BOOT pin cannot open pairing windows by itself.
 */
bool pairing_button_poll(pairing_button_t *button, bool pressed, int64_t now_ms);

#endif /* PAIRING_BUTTON_H */
