#include "keypad_input.h"

#include <string.h>

static const char s_electrode_map[12] = {
    '1', '2', '3', '4', '5', '6', '7', '8', '9', '*', '0', '#',
};

static void secure_clear(void *value, size_t length)
{
    volatile unsigned char *cursor = value;
    while (length-- > 0U) *cursor++ = 0U;
}

keypad_touch_result_t keypad_decode_touch(uint16_t current, uint16_t previous,
                                          char *out_key)
{
    if (out_key == NULL) return KEYPAD_TOUCH_INVALID;
    *out_key = 0;
    current &= 0x0FFFU;
    previous &= 0x0FFFU;

    if (current == 0U) {
        return previous == 0U ? KEYPAD_TOUCH_NONE : KEYPAD_TOUCH_RELEASE;
    }

    /* Edge detection: detect newly touched electrodes */
    uint16_t newly_touched = current & (uint16_t)(~previous);
    if (newly_touched != 0U) {
        /* Reject multi-touch / noise burst where more than 1 new electrode triggers simultaneously */
        if ((newly_touched & (uint16_t)(newly_touched - 1U)) != 0U) {
            return KEYPAD_TOUCH_INVALID;
        }

        for (size_t i = 0; i < sizeof(s_electrode_map); ++i) {
            if ((newly_touched & (uint16_t)(1U << i)) != 0U) {
                *out_key = s_electrode_map[i];
                return KEYPAD_TOUCH_KEY_DOWN;
            }
        }
    }

    return KEYPAD_TOUCH_NONE;
}

void keypad_session_clear(keypad_session_t *session)
{
    if (session == NULL) return;
    secure_clear(session->digits, sizeof(session->digits));
    session->active = false;
    session->length = 0U;
    session->last_key_ms = 0;
}

void keypad_session_init(keypad_session_t *session)
{
    keypad_session_clear(session);
}

static void clear_submission(keypad_submission_t *submission)
{
    if (submission == NULL) return;
    secure_clear(submission->digits, sizeof(submission->digits));
    submission->length = 0U;
}

keypad_input_result_t keypad_session_feed(keypad_session_t *session, char key,
                                          int64_t now_ms,
                                          keypad_submission_t *out_submission)
{
    if (session == NULL) return KEYPAD_INPUT_INVALID;

    if (key == '*') {
        /* '*' on an already-open but still empty frame is the explicit cancel
         * gesture; anything else restarts the frame and discards the buffer. */
        bool cancel = session->active && session->length == 0U;
        keypad_session_clear(session);
        if (cancel) return KEYPAD_INPUT_CANCELLED;
        session->active = true;
        session->last_key_ms = now_ms;
        return KEYPAD_INPUT_STARTED;
    }

    if (key == '#') {
        if (!session->active) return KEYPAD_INPUT_IGNORED;
        if (session->length == 0U) {
            keypad_session_clear(session);
            return KEYPAD_INPUT_CANCELLED;
        }
        if (out_submission != NULL) {
            clear_submission(out_submission);
            memcpy(out_submission->digits, session->digits, session->length);
            out_submission->digits[session->length] = 0;
            out_submission->length = session->length;
        }
        keypad_session_clear(session);
        return KEYPAD_INPUT_SUBMITTED;
    }

    if (key < '0' || key > '9') return KEYPAD_INPUT_INVALID;

    /* A digit outside a frame is dropped: only '*' opens a frame, so a stray
     * touch on an idle keypad can never begin assembling a PIN. */
    if (!session->active) return KEYPAD_INPUT_IGNORED;

    session->last_key_ms = now_ms;
    if (session->length >= KEYPAD_SUBMISSION_MAX_DIGITS) {
        keypad_session_clear(session);
        return KEYPAD_INPUT_OVERFLOW;
    }

    session->digits[session->length++] = key;
    session->digits[session->length] = 0;
    return KEYPAD_INPUT_ACCEPTED;
}

keypad_input_result_t keypad_session_tick(keypad_session_t *session, int64_t now_ms)
{
    if (session == NULL || !session->active) return KEYPAD_INPUT_IGNORED;
    if (now_ms - session->last_key_ms >= KEYPAD_SESSION_TIMEOUT_MS) {
        keypad_session_clear(session);
        return KEYPAD_INPUT_TIMED_OUT;
    }
    return KEYPAD_INPUT_IGNORED;
}
