#include "tzm1026_enroll.h"

/*
 * Pure 3C3R enrollment sequencer. Per stage: show PLACE, wait for the
 * debounced finger, send exactly one documented command frame, validate one
 * bounded ACK, then (between stages) require a debounced finger removal.
 * Every non-success ACK aborts immediately and fails closed.
 */

tzm1026_op_status_t tzm1026_enroll_3c3r_run(const tzm1026_enroll_io_t *io,
                                            uint16_t user_id)
{
    if (io == NULL || io->show == NULL || io->wait_touch == NULL ||
            io->transact == NULL || user_id == 0U ||
            user_id > TZM1026_MAX_USER_ID) {
        return TZM1026_OP_UNDEFINED;
    }

    static const fp_maintenance_ui_t place_screens[3] = {
        FP_MAINTENANCE_UI_PLACE_1,
        FP_MAINTENANCE_UI_PLACE_2,
        FP_MAINTENANCE_UI_PLACE_3,
    };
    static const uint8_t stage_commands[3] = {
        TZM1026_CMD_ENROLL_STAGE1,
        TZM1026_CMD_ENROLL_STAGE2,
        TZM1026_CMD_ENROLL_STAGE3,
    };

    for (size_t stage = 0; stage < 3U; stage++) {
        io->show(io->ctx, place_screens[stage]);
        if (!io->wait_touch(io->ctx, true)) return TZM1026_OP_TOUCH_TIMEOUT;

        uint8_t frame[TZM1026_SFM_FRAME_SIZE];
        if (stage == 0U) {
            tzm1026_build_command(stage_commands[stage],
                    (uint8_t)(user_id >> 8), (uint8_t)(user_id & 0xFFU),
                    TZM1026_ENROLL_ROLE_NORMAL, frame);
        } else {
            tzm1026_build_command(stage_commands[stage], 0x00, 0x00, 0x00,
                    frame);
        }

        tzm1026_ack_t ack;
        tzm1026_enroll_io_status_t io_status =
                io->transact(io->ctx, frame, &ack);
        if (io_status == TZM1026_ENROLL_IO_TIMEOUT) {
            return TZM1026_OP_COMM_TIMEOUT;
        }
        if (io_status != TZM1026_ENROLL_IO_OK) return TZM1026_OP_COMM_ERROR;

        tzm1026_op_status_t status = tzm1026_decode_enroll_stage(
                &ack, stage_commands[stage], user_id);
        if (status != TZM1026_OP_SUCCESS) return status;

        if (stage < 2U) {
            io->show(io->ctx, FP_MAINTENANCE_UI_REMOVE);
            if (!io->wait_touch(io->ctx, false)) {
                return TZM1026_OP_TOUCH_TIMEOUT;
            }
        }
    }
    return TZM1026_OP_SUCCESS;
}
