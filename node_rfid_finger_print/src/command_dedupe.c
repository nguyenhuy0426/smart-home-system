#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "command_dedupe.h"

#include <string.h>

bool command_dedupe_accept(command_dedupe_t *state, const char *command,
                           int64_t now_ms, int64_t window_ms)
{
    if (state == NULL || command == NULL || command[0] == '\0' ||
            now_ms < 0 || window_ms < 0) {
        return false;
    }

    size_t length = strnlen(command, COMMAND_DEDUPE_MAX_COMMAND_LENGTH + 1U);
    if (length == 0 || length > COMMAND_DEDUPE_MAX_COMMAND_LENGTH) return false;

    if (state->valid && strcmp(state->command, command) == 0 &&
            now_ms >= state->accepted_at_ms &&
            now_ms - state->accepted_at_ms < window_ms) {
        return false;
    }

    memcpy(state->command, command, length);
    state->command[length] = '\0';
    state->accepted_at_ms = now_ms;
    state->valid = true;
    return true;
}
