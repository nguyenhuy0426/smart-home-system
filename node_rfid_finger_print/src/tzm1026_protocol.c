#include "tzm1026_protocol.h"

#include <string.h>

uint8_t tzm1026_sfm_checksum(const uint8_t frame[TZM1026_SFM_FRAME_SIZE])
{
    if (frame == NULL) return 0;
    uint8_t checksum = 0;
    for (size_t index = 1; index <= 5; index++) checksum ^= frame[index];
    return checksum;
}

tzm1026_frame_status_t tzm1026_parse_frame(const uint8_t *frame,
                                           size_t frame_length,
                                           tzm1026_ack_t *out_ack)
{
    if (frame == NULL || out_ack == NULL) return TZM1026_FRAME_NULL;
    memset(out_ack, 0, sizeof(*out_ack));
    if (frame_length != TZM1026_SFM_FRAME_SIZE) return TZM1026_FRAME_LENGTH;
    if (frame[0] != TZM1026_SFM_FRAME_MARKER) return TZM1026_FRAME_START;
    if (frame[7] != TZM1026_SFM_FRAME_MARKER) return TZM1026_FRAME_END;
    if (frame[5] != 0) return TZM1026_FRAME_RESERVED;
    if (frame[6] != tzm1026_sfm_checksum(frame)) return TZM1026_FRAME_CHECKSUM;

    out_ack->command = frame[1];
    out_ack->q1 = frame[2];
    out_ack->q2 = frame[3];
    out_ack->q3 = frame[4];
    out_ack->reserved = frame[5];
    return TZM1026_FRAME_OK;
}

tzm1026_frame_status_t tzm1026_parse_ack(const uint8_t *frame,
                                         size_t frame_length,
                                         uint8_t expected_command,
                                         tzm1026_ack_t *out_ack)
{
    tzm1026_frame_status_t status = tzm1026_parse_frame(
            frame, frame_length, out_ack);
    if (status != TZM1026_FRAME_OK) return status;
    return out_ack->command == expected_command
            ? TZM1026_FRAME_OK : TZM1026_FRAME_COMMAND;
}

bool tzm1026_fd_zero_compat_frame_valid(const uint8_t *frame,
                                        size_t frame_length)
{
    tzm1026_ack_t ack;
    return tzm1026_parse_ack(frame, frame_length, 0xFDU, &ack) ==
            TZM1026_FRAME_OK && ack.q3 == 0x00U && ack.reserved == 0x00U;
}

bool tzm1026_decode_user_count(const tzm1026_ack_t *ack,
                               uint16_t *out_user_count)
{
    if (ack == NULL || out_user_count == NULL ||
            ack->command != TZM1026_CMD_USER_COUNT ||
            ack->q3 != 0x00U || ack->reserved != 0x00U) {
        return false;
    }
    uint16_t user_count = (uint16_t)(((uint16_t)ack->q1 << 8) | ack->q2);
    if (user_count > TZM1026_MAX_USER_ID) return false;
    *out_user_count = user_count;
    return true;
}

void tzm1026_build_command(uint8_t command, uint8_t p1, uint8_t p2, uint8_t p3,
                           uint8_t out_frame[TZM1026_SFM_FRAME_SIZE])
{
    if (out_frame == NULL) return;
    out_frame[0] = TZM1026_SFM_FRAME_MARKER;
    out_frame[1] = command;
    out_frame[2] = p1;
    out_frame[3] = p2;
    out_frame[4] = p3;
    out_frame[5] = 0x00;
    out_frame[6] = tzm1026_sfm_checksum(out_frame);
    out_frame[7] = TZM1026_SFM_FRAME_MARKER;
}

/*
 * Canonical SFM F5-family status labels. Because every non-success status is
 * fail-closed, a mislabeled documented code only changes display/log wording,
 * never authorization. Anything not listed decodes to UNDEFINED.
 */
tzm1026_op_status_t tzm1026_map_ack_status(uint8_t q3)
{
    switch (q3) {
    case 0x00U: return TZM1026_OP_SUCCESS;
    case 0x01U: return TZM1026_OP_FAIL;
    case 0x04U: return TZM1026_OP_DB_FULL;
    case 0x05U: return TZM1026_OP_NO_USER;
    case 0x06U: return TZM1026_OP_DUPLICATE;
    case 0x07U: return TZM1026_OP_DUPLICATE;
    case 0x08U: return TZM1026_OP_TIMEOUT;
    case 0x0AU: return TZM1026_OP_HARDWARE_ERROR;
    case 0x10U: return TZM1026_OP_IMAGE_ERROR;
    case 0x11U: return TZM1026_OP_ALGORITHM_FAIL;
    case 0x12U: return TZM1026_OP_HOMOLOGY_FAIL;
    case 0x18U: return TZM1026_OP_INTERRUPTED;
    default: return TZM1026_OP_UNDEFINED;
    }
}

bool tzm1026_decode_unused_user_id(const tzm1026_ack_t *ack,
                                   uint16_t *out_user_id)
{
    if (ack == NULL || out_user_id == NULL ||
            ack->command != TZM1026_CMD_UNUSED_USER_ID ||
            ack->q3 != 0x00U || ack->reserved != 0x00U) {
        return false;
    }
    uint16_t user_id = (uint16_t)(((uint16_t)ack->q1 << 8) | ack->q2);
    if (user_id == 0U || user_id > TZM1026_MAX_USER_ID) return false;
    *out_user_id = user_id;
    return true;
}

tzm1026_op_status_t tzm1026_decode_enroll_stage(const tzm1026_ack_t *ack,
                                                uint8_t stage_command,
                                                uint16_t selected_user_id)
{
    if (ack == NULL || ack->command != stage_command ||
            ack->reserved != 0x00U ||
            (stage_command != TZM1026_CMD_ENROLL_STAGE1 &&
             stage_command != TZM1026_CMD_ENROLL_STAGE2 &&
             stage_command != TZM1026_CMD_ENROLL_STAGE3)) {
        return TZM1026_OP_UNDEFINED;
    }
    tzm1026_op_status_t status = tzm1026_map_ack_status(ack->q3);
    if (status != TZM1026_OP_SUCCESS) return status;
    if (stage_command == TZM1026_CMD_ENROLL_STAGE3) {
        uint16_t echoed = (uint16_t)(((uint16_t)ack->q1 << 8) | ack->q2);
        if (echoed != selected_user_id) return TZM1026_OP_UNDEFINED;
    }
    return TZM1026_OP_SUCCESS;
}

tzm1026_op_status_t tzm1026_decode_delete_ack(const tzm1026_ack_t *ack)
{
    if (ack == NULL || ack->command != TZM1026_CMD_DELETE_USER ||
            ack->reserved != 0x00U) {
        return TZM1026_OP_UNDEFINED;
    }
    return tzm1026_map_ack_status(ack->q3);
}

tzm1026_recognition_semantics_t tzm1026_decode_recognition(
        const tzm1026_ack_t *ack, tzm1026_recognition_result_t *out_result)
{
    if (ack == NULL || out_result == NULL ||
            ack->command != TZM1026_CMD_RECOGNIZE || ack->reserved != 0x00U) {
        return TZM1026_RECOGNITION_INVALID;
    }
    memset(out_result, 0, sizeof(*out_result));
    uint16_t user_id = (uint16_t)(((uint16_t)ack->q1 << 8) | ack->q2);
    out_result->user_id = user_id;
    out_result->observed_q3 = ack->q3;

    if (ack->q3 == 0x18U) return TZM1026_RECOGNITION_INTERRUPTED;
    if (user_id == 0U && ack->q3 == 0x00U) return TZM1026_RECOGNITION_NO_MATCH;
    if (user_id != 0U && user_id <= TZM1026_MAX_USER_ID &&
            ack->q3 >= 0x01U && ack->q3 <= 0x03U) {
        out_result->role = ack->q3;
        return TZM1026_RECOGNITION_MATCH;
    }
    /* 0x83 and every other undocumented tuple stay unverified and denied. */
    return TZM1026_RECOGNITION_UNVERIFIED;
}

void tzm1026_stream_parser_init(tzm1026_stream_parser_t *parser)
{
    if (parser != NULL) memset(parser, 0, sizeof(*parser));
}

tzm1026_frame_status_t tzm1026_stream_parser_push(
        tzm1026_stream_parser_t *parser, uint8_t byte,
        uint8_t expected_command, tzm1026_ack_t *out_ack)
{
    if (parser == NULL || out_ack == NULL) return TZM1026_FRAME_NULL;
    if (parser->frame_length == 0 && byte != TZM1026_SFM_FRAME_MARKER) {
        parser->discarded_bytes++;
        return TZM1026_FRAME_INCOMPLETE;
    }

    parser->frame[parser->frame_length++] = byte;
    if (parser->frame_length < TZM1026_SFM_FRAME_SIZE) {
        return TZM1026_FRAME_INCOMPLETE;
    }

    memcpy(parser->last_frame, parser->frame, TZM1026_SFM_FRAME_SIZE);
    parser->frame_length = 0;
    parser->complete_frames++;
    tzm1026_frame_status_t status = tzm1026_parse_ack(
            parser->last_frame, TZM1026_SFM_FRAME_SIZE,
            expected_command, out_ack);

    if (status != TZM1026_FRAME_OK && status != TZM1026_FRAME_COMMAND) {
        /* A false start can contain the beginning of the real frame. Retain
         * the first later marker so the caller can continue feeding bytes
         * without losing synchronization. A structurally valid but stale
         * command is a complete frame and therefore does not use this path. */
        for (size_t index = 1; index < TZM1026_SFM_FRAME_SIZE; index++) {
            if (parser->last_frame[index] != TZM1026_SFM_FRAME_MARKER) continue;
            parser->frame_length = TZM1026_SFM_FRAME_SIZE - index;
            memmove(parser->frame, parser->last_frame + index,
                    parser->frame_length);
            break;
        }
    }
    return status;
}
