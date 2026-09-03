#include "fingerprint_maintenance.h"

/*
 * Fingerprint maintenance engine. The relay is forced OFF before any module
 * traffic and re-asserted OFF on every exit path. The protocol compatibility
 * gate (READY, FE/FD resync, 0x09 user count, 0x0D unused ID) must pass
 * before the first enrollment command is ever sent. After module enrollment
 * succeeds, the NVS allowlist is written first and verified against a fresh
 * 0x09 user count; any failure rolls the module user back with the verified
 * delete command.
 */

static fp_maintenance_result_t finish(const fp_maintenance_ops_t *ops,
                                      fp_maintenance_ui_t screen,
                                      fp_maintenance_result_t result)
{
    ops->show(ops->ctx, screen);
    ops->relay_force_off(ops->ctx);
    return result;
}

fp_maintenance_result_t fp_maintenance_run_enrollment(
        const fp_maintenance_ops_t *ops)
{
    if (ops == NULL || ops->relay_force_off == NULL ||
            ops->module_ready == NULL || ops->resync == NULL ||
            ops->get_user_count == NULL || ops->get_unused_user_id == NULL ||
            ops->enroll_3c3r == NULL || ops->delete_module_user == NULL ||
            ops->store_enroll == NULL || ops->store_delete == NULL ||
            ops->show == NULL) {
        return FP_MAINTENANCE_GATE_FAILED;
    }

    ops->relay_force_off(ops->ctx);
    ops->show(ops->ctx, FP_MAINTENANCE_UI_START);

    uint16_t count_before = 0;
    uint16_t user_id = 0;
    bool gate_ok = ops->module_ready(ops->ctx) && ops->resync(ops->ctx) &&
            ops->get_user_count(ops->ctx, &count_before) &&
            ops->get_unused_user_id(ops->ctx, &user_id) &&
            user_id != 0U && user_id <= TZM1026_MAX_USER_ID;
    if (!gate_ok) {
        /* Abort without ever sending the 0x01 enrollment command. */
        return finish(ops, FP_MAINTENANCE_UI_FAILED,
                FP_MAINTENANCE_GATE_FAILED);
    }
    if (ops->id_mark != NULL && !ops->id_mark(ops->ctx, user_id)) {
        /* Without a persisted claim the ID could be handed out again after a
         * reboot; refusing here is what prevents enrolling onto an occupied
         * ID and later rolling that template away from its real owner. */
        return finish(ops, FP_MAINTENANCE_UI_FAILED,
                FP_MAINTENANCE_GATE_FAILED);
    }

    tzm1026_op_status_t enroll_status = ops->enroll_3c3r(ops->ctx, user_id);
    ops->relay_force_off(ops->ctx);
    switch (enroll_status) {
    case TZM1026_OP_SUCCESS:
        break;
    case TZM1026_OP_DUPLICATE:
        return finish(ops, FP_MAINTENANCE_UI_DUPLICATE,
                FP_MAINTENANCE_ENROLL_DUPLICATE);
    case TZM1026_OP_TIMEOUT:
    case TZM1026_OP_TOUCH_TIMEOUT:
    case TZM1026_OP_COMM_TIMEOUT:
        return finish(ops, FP_MAINTENANCE_UI_TIMEOUT,
                FP_MAINTENANCE_ENROLL_TIMEOUT);
    default:
        return finish(ops, FP_MAINTENANCE_UI_FAILED,
                FP_MAINTENANCE_ENROLL_FAILED);
    }

    bool already_enrolled = false;
    bool stored = ops->store_enroll(ops->ctx, user_id, &already_enrolled);
    uint16_t count_after = 0;
    bool verified = stored &&
            ops->get_user_count(ops->ctx, &count_after) &&
            count_after > count_before;
    if (verified) {
        return finish(ops, FP_MAINTENANCE_UI_SUCCESS, FP_MAINTENANCE_SUCCESS);
    }

    /* NVS write or user-count verification failed: remove the module user
     * and any stored hash so no partially enrolled ID can ever authorize. */
    ops->show(ops->ctx, FP_MAINTENANCE_UI_ROLLBACK);
    bool module_deleted = ops->delete_module_user(ops->ctx, user_id);
    bool store_deleted = ops->store_delete(ops->ctx, user_id);
    if (ops->id_release != NULL) {
        (void)ops->id_release(ops->ctx, user_id);
    }
    ops->relay_force_off(ops->ctx);
    if (module_deleted && store_deleted) return FP_MAINTENANCE_ROLLED_BACK;
    return finish(ops, FP_MAINTENANCE_UI_FAILED,
            FP_MAINTENANCE_PARTIAL_ENROLLMENT);
}
