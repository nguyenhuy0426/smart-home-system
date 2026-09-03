#include "command_dedupe.h"

#include <assert.h>
#include <stdio.h>

static void test_first_command_is_accepted(void)
{
    command_dedupe_t state = {0};
    assert(command_dedupe_accept(&state, "*000#", 1000, 1000));
}

static void test_same_command_is_suppressed_only_inside_window(void)
{
    command_dedupe_t state = {0};
    assert(command_dedupe_accept(&state, "*001#", 1000, 1000));
    assert(!command_dedupe_accept(&state, "*001#", 1999, 1000));
    assert(command_dedupe_accept(&state, "*001#", 2000, 1000));
}

static void test_different_command_is_not_suppressed(void)
{
    command_dedupe_t state = {0};
    assert(command_dedupe_accept(&state, "*000#", 1000, 1000));
    assert(command_dedupe_accept(&state, "*005#", 1001, 1000));
}

int main(void)
{
    test_first_command_is_accepted();
    test_same_command_is_suppressed_only_inside_window();
    test_different_command_is_not_suppressed();
    puts("command_dedupe_tests: all tests passed");
    return 0;
}
