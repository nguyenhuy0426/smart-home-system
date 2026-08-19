#ifndef ACCESS_I2C_BUS_H
#define ACCESS_I2C_BUS_H

/*
 * Owner of the single I2C master bus on BOARD_I2C_SDA_GPIO / BOARD_I2C_SCL_GPIO.
 *
 * The MPR121 keypad is currently the only device on those wires, but the bus
 * stays a shared resource with a single owner: a reset is a bus-wide operation,
 * so a driver recovering from one bad transfer would otherwise silently drop
 * every other device's configuration, and a teardown would delete a bus other
 * drivers still hold device handles on. Drivers ask this module for the handle
 * instead, and recovery goes through access_i2c_bus_recover().
 */

#include "driver/i2c_master.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Create the shared bus. Idempotent; call before initializing any device on
 * it. Returns false only if the controller itself cannot be brought up, in
 * which case the keypad stays unavailable. */
bool access_i2c_bus_init(void);

/* Bus handle, or NULL before a successful access_i2c_bus_init(). */
i2c_master_bus_handle_t access_i2c_bus_handle(void);

/*
 * Probe every 7-bit address and log which ones answered. Run automatically by
 * access_i2c_bus_init(). A single responder is a real device; a wall of
 * responders means SDA is held low, because an ACK is only SDA low at the
 * ninth clock and a stuck line answers for everybody.
 */
void access_i2c_bus_scan(void);

/* Drive the documented recovery sequence for a wedged bus (clock pulses to
 * free a slave holding SDA low, then a STOP). Every device on the bus is
 * affected, so callers must be recovering the bus, not one unhappy device. */
void access_i2c_bus_recover(const char *reason);

#ifdef __cplusplus
}
#endif

#endif /* ACCESS_I2C_BUS_H */
