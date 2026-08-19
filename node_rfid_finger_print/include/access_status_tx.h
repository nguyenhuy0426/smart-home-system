#ifndef ACCESS_STATUS_TX_H
#define ACCESS_STATUS_TX_H

#include "access_status_link.h"

#include <stdbool.h>
#include <stdint.h>

/* Starts the publisher task. */
bool access_status_tx_start(void);

/* Triggers immediate transmission of current status snapshot without waiting for periodic timer. */
void access_status_tx_notify_due(void);

/* Module readiness, from the same runtime state the node already tracks. */
void access_status_tx_set_modules(access_status_module_state_t rfid,
                                  access_status_module_state_t fingerprint,
                                  access_status_module_state_t keypad);

/* Number of digits currently buffered in an open keypad frame. */
void access_status_tx_set_keypad_digits(uint8_t count);

/* Latest completed access event. */
void access_status_tx_set_last_event(access_status_event_kind_t kind,
                                     access_status_result_t result);

/* ACCESS_STATUS_FLAG_* bitmask. */
void access_status_tx_set_flags(uint8_t flags);

#endif /* ACCESS_STATUS_TX_H */
