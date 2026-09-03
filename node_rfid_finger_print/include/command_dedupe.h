#ifndef COMMAND_DEDUPE_H
#define COMMAND_DEDUPE_H

#include <stdbool.h>
#include <stdint.h>

/* A small, transport-agnostic guard against an immediately repeated remote
 * administrative command. It deliberately has no FreeRTOS dependency so the
 * timing rule remains host-testable. Synchronization is owned by its caller. */
#define COMMAND_DEDUPE_MAX_COMMAND_LENGTH 31U

typedef struct {
    char command[COMMAND_DEDUPE_MAX_COMMAND_LENGTH + 1U];
    int64_t accepted_at_ms;
    bool valid;
} command_dedupe_t;

bool command_dedupe_accept(command_dedupe_t *state, const char *command,
                           int64_t now_ms, int64_t window_ms);

#endif
