#ifndef RELAY_H
#define RELAY_H

#include "freertos/FreeRTOS.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    RELAY_REQUEST_FAILED = -1,
    RELAY_REQUEST_ACCEPTED = 0,
    RELAY_REQUEST_ALREADY_SATISFIED = 1,
} relay_request_result_t;

bool relay_init(int gpio_pin, int active_level, uint32_t release_delay_ms,
                BaseType_t task_core);
relay_request_result_t relay_hold_on_while_card_present(void);
relay_request_result_t relay_release_after_5000_ms(void);
void relay_force_off(void);
bool relay_is_unlocked(void);

#endif
