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

/*
 * Outcome of one bounded ACK receive. Public so the diagnostic log can render
 * the same names the driver logs, without duplicating the mapping.
 */
typedef enum {
    SFM_RX_COMPLETE = 0,
    SFM_RX_NO_BYTES,
    SFM_RX_PARTIAL,
    SFM_RX_BAD_START,
    SFM_RX_BAD_END,
    SFM_RX_BAD_RESERVED,
    SFM_RX_BAD_CHECKSUM,
    SFM_RX_WRONG_COMMAND,
    SFM_RX_UART_ERROR,
} sfm_rx_status_t;

/*
 * One completed UART transaction, reported to an optional observer. Purely
 * informational: the sink cannot change the driver's decision, and the driver
 * ignores whatever it does. Fired synchronously from the calling task, after
 * the ACK was received or the command timed out.
 */
typedef struct {
    uint8_t command;                        /* command byte that was sent */
    uint8_t rx_status;                      /* sfm_rx_status_t */
    uint8_t q1;                             /* zero unless rx_status == COMPLETE */
    uint8_t q2;
    uint8_t q3;
    uint8_t raw_length;                     /* valid bytes in raw[] */
    uint8_t raw[TZM1026_SFM_FRAME_SIZE];    /* first bytes actually received */
    uint16_t duration_ms;                   /* TX start to ACK or timeout */
    int touch_level;                        /* TOUCH_OUT level after the command */
} tzm1026_transaction_diag_t;

typedef void (*tzm1026_diag_sink_t)(void *ctx,
        const tzm1026_transaction_diag_t *diag);

/*
 * Installs (or with sink == NULL removes) the transaction observer. Must be
 * called from the same task that owns the driver, before any command runs.
 */
void tzm1026_set_diag_sink(tzm1026_diag_sink_t sink, void *ctx);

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
