#ifndef MPR121_KEYPAD_H
#define MPR121_KEYPAD_H

#include "driver/i2c_master.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * MPR121 capacitive touch 3x4 keypad driver.
 *
 * The MPR121 is a 12-electrode capacitive touch controller. Each electrode maps
 * to one key in a 3x4 matrix:
 *
 *   Electrode  0 → '1'    1 → '2'    2 → '3'
 *   Electrode  3 → '4'    4 → '5'    5 → '6'
 *   Electrode  6 → '7'    7 → '8'    8 → '9'
 *   Electrode  9 → '*'   10 → '0'   11 → '#'
 *
 * Sits on the access_i2c_bus wires (SDA=GPIO8, SCL=GPIO9) at the one bus
 * clock, BOARD_I2C_SCL_HZ, at address 0x5A (MPR121 default with ADDR
 * unconnected or grounded).
 *
 * Failure policy: if the MPR121 is absent or fails, the keypad module stays
 * disabled and all scan calls return false. The access-control pipeline is
 * never blocked by a missing keypad — RFID and fingerprint remain operational.
 */

/* Initialize the MPR121 on the shared bus, which access_i2c_bus_init() must
 * already have created. Returns true if the MPR121 ACKs and configuration
 * succeeds. */
bool mpr121_keypad_init(void);

/* Returns true if the MPR121 was successfully initialized and is operational. */
bool mpr121_keypad_is_ready(void);

/* Poll the MPR121 touch status registers. Returns the currently pressed key
 * character ('0'..'9', '*', '#') or '\0' if no key is pressed or an error
 * occurred. Only the first detected key is returned (no multi-key support).
 * Debouncing is handled internally; a key must be released before it can
 * trigger again. */
char mpr121_keypad_scan(void);

/* Returns and clears a latched transport/rollover fault.  Callers must cancel
 * the active framed session when this is true so a malformed touch sequence
 * can never complete a previously entered PIN or command. */
bool mpr121_keypad_take_fault(void);

/* Log one bring-up diagnostic line: raw touch bitmap, out-of-range bitmap, the
 * configured touch threshold, and the per-electrode baseline-minus-filtered
 * delta that the part compares against that threshold.  Intended for bounded
 * hardware validation, not steady-state operation. */
void mpr121_keypad_log_diagnostics(void);

#endif /* MPR121_KEYPAD_H */
