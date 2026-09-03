#ifndef FINGERPRINT_MAINTENANCE_H
#define FINGERPRINT_MAINTENANCE_H

#include "tzm1026_protocol.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * Pure fingerprint maintenance engine. Every hardware, driver, display, and
 * NVS effect is injected through fp_maintenance_ops_t so the protocol gate,
 * 3C3R enrollment, NVS synchronization, and rollback ordering are fully
 * host-testable. The relay must stay OFF for the entire maintenance flow;
 * the engine re-asserts OFF on every exit path.
 */

typedef enum {
    FP_MAINTENANCE_UI_START = 0,
    FP_MAINTENANCE_UI_PLACE_1,
    FP_MAINTENANCE_UI_PLACE_2,
    FP_MAINTENANCE_UI_PLACE_3,
    FP_MAINTENANCE_UI_REMOVE,
    FP_MAINTENANCE_UI_SUCCESS,
    FP_MAINTENANCE_UI_DUPLICATE,
    FP_MAINTENANCE_UI_TIMEOUT,
    FP_MAINTENANCE_UI_FAILED,
    FP_MAINTENANCE_UI_ROLLBACK,
} fp_maintenance_ui_t;

typedef enum {
    FP_MAINTENANCE_SUCCESS = 0,
    FP_MAINTENANCE_GATE_FAILED,
    FP_MAINTENANCE_ENROLL_DUPLICATE,
    FP_MAINTENANCE_ENROLL_TIMEOUT,
    FP_MAINTENANCE_ENROLL_FAILED,
    FP_MAINTENANCE_ROLLED_BACK,
    FP_MAINTENANCE_PARTIAL_ENROLLMENT,
} fp_maintenance_result_t;

typedef struct {
    void *ctx;
    void (*relay_force_off)(void *ctx);
    bool (*module_ready)(void *ctx);
    bool (*resync)(void *ctx);
    bool (*get_user_count)(void *ctx, uint16_t *out_count);
    bool (*get_unused_user_id)(void *ctx, uint16_t *out_user_id);
    tzm1026_op_status_t (*enroll_3c3r)(void *ctx, uint16_t user_id);
    bool (*delete_module_user)(void *ctx, uint16_t user_id);
    bool (*store_enroll)(void *ctx, uint16_t user_id,
                         bool *out_already_enrolled);
    bool (*store_delete)(void *ctx, uint16_t user_id);
    void (*show)(void *ctx, fp_maintenance_ui_t state);
    /*
     * Optional persistent ID-allocator hooks (fp_id_alloc.h). id_mark is
     * called after the gate and before any module command: a false return
     * aborts the enrollment without ever sending 0x01, which is what stops
     * the count+1 fallback from handing out an occupied ID and the rollback
     * from deleting another user's template. id_release runs on the rollback
     * path. NULL skips the hook so the existing behavior is preserved.
     */
    bool (*id_mark)(void *ctx, uint16_t user_id);
    bool (*id_release)(void *ctx, uint16_t user_id);
} fp_maintenance_ops_t;

fp_maintenance_result_t fp_maintenance_run_enrollment(
        const fp_maintenance_ops_t *ops);

#endif
