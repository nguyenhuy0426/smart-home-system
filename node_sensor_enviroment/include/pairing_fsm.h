#ifndef PAIRING_FSM_H
#define PAIRING_FSM_H

#include "prov_qr.h"
#include "prov_seal.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PAIRING_TIMEOUT_MS 120000 /* 120 seconds */

typedef enum {
    PAIRING_STATE_IDLE = 0,
    PAIRING_STATE_ACTIVE = 1,
    PAIRING_STATE_APPLYING = 2,
} pairing_state_t;

/* Returns false when the QR could not be put in front of the operator (no
 * display, I2C/SPI failure, encoder overflow). The OOB only reaches the
 * operator through this channel, so a false here must abort the session
 * instead of leaving a beacon whose secret nobody can read. */
typedef bool (*pairing_display_qr_fn_t)(const char *qr_text);
typedef void (*pairing_restore_display_fn_t)(void);
/* node_id lets the handler advertise the QR's NODEID so the gateway can target
 * exactly the node whose QR was scanned instead of any unprovisioned device. */
typedef void (*pairing_enable_mesh_beacon_fn_t)(const uint8_t *oob, size_t oob_len,
                                               const char *node_id);
typedef void (*pairing_disable_mesh_beacon_fn_t)(void);

typedef struct {
    pairing_display_qr_fn_t display_qr;
    pairing_restore_display_fn_t restore_display;
    pairing_enable_mesh_beacon_fn_t enable_beacon;
    pairing_disable_mesh_beacon_fn_t disable_beacon;
} pairing_callbacks_t;

void pairing_fsm_init(const pairing_callbacks_t *callbacks);

/**
 * Start pairing session: generate random OOB in RAM, format QR, render on display,
 * enable unprovisioned beacon with Static OOB.
 */
bool pairing_fsm_start(prov_node_type_t node_type, const char *node_id);

/**
 * Check if pairing mode is currently active (within 120s window).
 */
bool pairing_fsm_is_active(void);

/**
 * Get the current active OOB secret (16 bytes).
 */
bool pairing_fsm_get_oob(uint8_t *out_oob, size_t oob_size);

/**
 * Periodic tick to check for 120s timeout. Wipes OOB on expiration.
 */
void pairing_fsm_tick(int64_t now_ms);

/**
 * Cancel pairing and securely zeroize OOB in RAM.
 */
void pairing_fsm_cancel(void);

/**
 * Mark pairing successful and transitioning to applying/rebooting state.
 */
void pairing_fsm_complete(void);

pairing_state_t pairing_fsm_get_state(void);

#ifdef __cplusplus
}
#endif

#endif /* PAIRING_FSM_H */
