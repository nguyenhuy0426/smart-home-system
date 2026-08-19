#ifndef KEYPAD_INPUT_H
#define KEYPAD_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KEYPAD_SUBMISSION_MAX_DIGITS 12U
#define KEYPAD_SESSION_TIMEOUT_MS 15000LL

/* Administrative tokens are exactly three digits (*000# .. *009#); door,
 * master, and visitor PINs are longer, so a token can never collide with a
 * PIN. */
#define KEYPAD_COMMAND_TOKEN_DIGITS 3U

typedef enum {
    KEYPAD_TOUCH_NONE = 0,
    KEYPAD_TOUCH_KEY_DOWN,
    KEYPAD_TOUCH_RELEASE,
    KEYPAD_TOUCH_INVALID,
} keypad_touch_result_t;

typedef enum {
    KEYPAD_INPUT_IGNORED = 0,
    KEYPAD_INPUT_STARTED,
    KEYPAD_INPUT_ACCEPTED,
    KEYPAD_INPUT_CANCELLED,
    KEYPAD_INPUT_SUBMITTED,
    KEYPAD_INPUT_INVALID,
    KEYPAD_INPUT_OVERFLOW,
    KEYPAD_INPUT_TIMED_OUT,
} keypad_input_result_t;

typedef struct {
    char digits[KEYPAD_SUBMISSION_MAX_DIGITS + 1U];
    size_t length;
} keypad_submission_t;

typedef struct {
    bool active;
    size_t length;
    char digits[KEYPAD_SUBMISSION_MAX_DIGITS + 1U];
    int64_t last_key_ms;
} keypad_session_t;

/* Decode a 12-bit MPR121 touch bitmap. A key is accepted only after a clean
 * release; rollover and direct key-to-key transitions return no character. */
keypad_touch_result_t keypad_decode_touch(uint16_t current, uint16_t previous,
                                          char *out_key);

void keypad_session_init(keypad_session_t *session);
void keypad_session_clear(keypad_session_t *session);

/*
 * Framed entry, exactly as specified for this node:
 *
 *   '*'  opens a new frame and discards whatever was buffered. Pressing '*'
 *        again while the frame is still empty is the explicit cancel gesture
 *        ("**") and returns KEYPAD_INPUT_CANCELLED.
 *   0-9  append to the open frame only. A digit outside a frame is IGNORED,
 *        so stray touches can never assemble a token.
 *   '#'  submits the open frame; a frame longer than 12 digits is cleared and
 *        reported as KEYPAD_INPUT_OVERFLOW.
 *
 * On KEYPAD_INPUT_SUBMITTED the caller owns *submission and must clear it.
 */
keypad_input_result_t keypad_session_feed(keypad_session_t *session, char key,
                                          int64_t now_ms,
                                          keypad_submission_t *submission);
keypad_input_result_t keypad_session_tick(keypad_session_t *session,
                                          int64_t now_ms);

#endif /* KEYPAD_INPUT_H */
