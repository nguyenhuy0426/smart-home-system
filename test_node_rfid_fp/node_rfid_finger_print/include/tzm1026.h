#ifndef TZM1026_H
#define TZM1026_H

#include "fingerprint_maintenance.h"
#include "tzm1026_protocol.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    TZM1026_SCAN_NO_FINGER = 0,
    TZM1026_SCAN_MATCH = 1,
    TZM1026_SCAN_NO_MATCH = 2,
    TZM1026_SCAN_TIMEOUT = -1,
    TZM1026_SCAN_MALFORMED = -2,
    TZM1026_SCAN_HARDWARE_ERROR = -3,
    TZM1026_SCAN_MODULE_ERROR = -4,
    TZM1026_SCAN_UNVERIFIED = -5,
} tzm1026_scan_status_t;

bool tzm1026_init(int uart_num, int tx_pin, int rx_pin, int touch_pin,
                  int touch_active_level, int baud_rate);
bool tzm1026_recover(void);
void tzm1026_deinit(void);
bool tzm1026_is_ready(void);
bool tzm1026_is_touched(void);
int tzm1026_touch_level(void);
tzm1026_scan_status_t tzm1026_scan_finger(uint16_t *page_id, uint16_t *match_score);

/* Bounded 0x09/0x0D queries. Any transport failure invalidates
 * synchronization so the owner task must run tzm1026_recover(). */
bool tzm1026_get_user_count(uint16_t *out_count);
bool tzm1026_get_unused_user_id(uint16_t *out_user_id);

/*
 * Verified delete command 0x04 with the big-endian user ID in P1/P2. The
 * verified ACK contract covers command echo, reserved byte, and status only;
 * no user-ID echo is proven for this module revision, so true means "delete
 * 0x04 acknowledged success", nothing stronger.
 */
bool tzm1026_delete_user(uint16_t user_id);

/*
 * Runs the full 3C3R enrollment (commands 0x01/0x02/0x03) for user_id with
 * debounced TOUCH_OUT place/remove gating between stages. `show` receives the
 * stage screens and may be NULL. The driver is guarded exactly like
 * recognition: no deinit/recover can run while a stage may be acquiring.
 */
tzm1026_op_status_t tzm1026_enroll_3c3r(uint16_t user_id,
        void (*show)(void *ctx, fp_maintenance_ui_t state), void *show_ctx);

#endif
