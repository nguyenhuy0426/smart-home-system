#ifndef TZM1026_ENROLL_H
#define TZM1026_ENROLL_H

#include "fingerprint_maintenance.h"
#include "tzm1026_protocol.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * Pure 3C3R (three-collect three-response) enrollment sequencer for the
 * TZM1026M fixed 8-byte protocol. UART transport, TOUCH_OUT debouncing, and
 * display effects are injected so the exact command bytes, finger
 * place/remove ordering, and fail-closed ACK handling are host-testable.
 */

typedef enum {
    TZM1026_ENROLL_IO_OK = 0,
    TZM1026_ENROLL_IO_TIMEOUT = -1,
    TZM1026_ENROLL_IO_ERROR = -2,
} tzm1026_enroll_io_status_t;

typedef struct {
    void *ctx;
    void (*show)(void *ctx, fp_maintenance_ui_t state);
    /* Debounced TOUCH_OUT wait; want_present selects finger place/remove.
     * Returns false on bounded timeout. */
    bool (*wait_touch)(void *ctx, bool want_present);
    /* Sends exactly one command frame and receives one bounded ACK. */
    tzm1026_enroll_io_status_t (*transact)(
            void *ctx, const uint8_t frame[TZM1026_SFM_FRAME_SIZE],
            tzm1026_ack_t *out_ack);
} tzm1026_enroll_io_t;

tzm1026_op_status_t tzm1026_enroll_3c3r_run(const tzm1026_enroll_io_t *io,
                                            uint16_t user_id);

#endif
