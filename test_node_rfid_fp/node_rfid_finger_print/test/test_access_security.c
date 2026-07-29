#include "access_authorization.h"
#include "access_credential_privacy.h"
#include "mfrc522_protocol.h"
#include "tzm1026_protocol.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t TEST_KEY[ACCESS_HMAC_KEY_SIZE] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
    0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F,
};

static void build_sfm_ack(uint8_t command, uint8_t q1, uint8_t q2, uint8_t q3,
                          uint8_t out[TZM1026_SFM_FRAME_SIZE])
{
    out[0] = TZM1026_SFM_FRAME_MARKER;
    out[1] = command;
    out[2] = q1;
    out[3] = q2;
    out[4] = q3;
    out[5] = 0;
    out[6] = tzm1026_sfm_checksum(out);
    out[7] = TZM1026_SFM_FRAME_MARKER;
}

static void test_unknown_card_never_unlocks(void)
{
    uint8_t enrolled_uid[] = {0x01, 0x02, 0x03, 0x04};
    uint8_t unknown_uid[] = {0x10, 0x20, 0x30, 0x40};
    char allowed[1][ACCESS_HASH_STRING_SIZE] = {{0}};
    char candidate[ACCESS_HASH_STRING_SIZE] = {0};
    assert(access_credential_hmac_sha256(enrolled_uid, sizeof(enrolled_uid),
            TEST_KEY, sizeof(TEST_KEY), allowed[0], sizeof(allowed[0])));
    assert(access_credential_hmac_sha256(unknown_uid, sizeof(unknown_uid),
            TEST_KEY, sizeof(TEST_KEY), candidate, sizeof(candidate)));
    bool allowlisted = access_authorization_hash_matches(candidate, allowed, 1);
    access_authorization_decision_t decision = access_authorization_evaluate(
            ACCESS_SENSOR_CREDENTIAL, allowlisted);
    assert(!allowlisted);
    assert(decision.result == ACCESS_RESULT_DENIED);
    assert(!decision.should_unlock);
}

static void test_valid_credential_unlocks(void)
{
    uint8_t uid[] = {0xDE, 0xAD, 0xBE, 0xEF};
    char allowed[1][ACCESS_HASH_STRING_SIZE] = {{0}};
    char candidate[ACCESS_HASH_STRING_SIZE] = {0};
    assert(access_credential_hmac_sha256(uid, sizeof(uid), TEST_KEY,
            sizeof(TEST_KEY), allowed[0], sizeof(allowed[0])));
    assert(access_credential_hmac_sha256(uid, sizeof(uid), TEST_KEY,
            sizeof(TEST_KEY), candidate, sizeof(candidate)));
    bool allowlisted = access_authorization_hash_matches(candidate, allowed, 1);
    access_authorization_decision_t decision = access_authorization_evaluate(
            ACCESS_SENSOR_CREDENTIAL, allowlisted);
    assert(allowlisted);
    assert(decision.result == ACCESS_RESULT_GRANTED);
    assert(decision.should_unlock);
}

static void test_missing_hardware_never_unlocks(void)
{
    access_authorization_decision_t decision = access_authorization_evaluate(
            ACCESS_SENSOR_MISSING, true);
    assert(decision.result == ACCESS_RESULT_SENSOR_ERROR);
    assert(!decision.should_unlock);
}

static void test_valid_f5_frames_are_accepted(void)
{
    uint8_t frame[TZM1026_SFM_FRAME_SIZE];
    tzm1026_ack_t ack;

    build_sfm_ack(0x09, 0x00, 0x2A, 0x00, frame);
    assert(tzm1026_parse_ack(frame, sizeof(frame), 0x09, &ack) ==
            TZM1026_FRAME_OK);
    assert(ack.command == 0x09);
    assert(ack.q1 == 0x00);
    assert(ack.q2 == 0x2A);
    assert(ack.q3 == 0x00);
    assert(ack.reserved == 0x00);

    build_sfm_ack(0x0C, 0x00, 0x2A, 0x03, frame);
    assert(tzm1026_parse_ack(frame, sizeof(frame), 0x0C, &ack) ==
            TZM1026_FRAME_OK);
    assert(ack.command == 0x0C);
    assert(ack.q1 == 0x00);
    assert(ack.q2 == 0x2A);
    assert(ack.q3 == 0x03);
}

static void test_sfm_checksum_error_is_rejected(void)
{
    uint8_t frame[TZM1026_SFM_FRAME_SIZE];
    tzm1026_ack_t ack;
    build_sfm_ack(0x09, 0x00, 0x00, 0x00, frame);
    frame[6] ^= 0x01;
    assert(tzm1026_parse_ack(frame, sizeof(frame), 0x09, &ack) ==
            TZM1026_FRAME_CHECKSUM);
}

static void test_sfm_framing_errors_are_rejected(void)
{
    uint8_t frame[TZM1026_SFM_FRAME_SIZE];
    tzm1026_ack_t ack;
    build_sfm_ack(0x09, 0x00, 0x00, 0x00, frame);
    frame[0] = 0x00;
    assert(tzm1026_parse_ack(frame, sizeof(frame), 0x09, &ack) ==
            TZM1026_FRAME_START);

    build_sfm_ack(0x09, 0x00, 0x00, 0x00, frame);
    frame[7] = 0x00;
    assert(tzm1026_parse_ack(frame, sizeof(frame), 0x09, &ack) ==
            TZM1026_FRAME_END);

    build_sfm_ack(0x09, 0x00, 0x00, 0x00, frame);
    frame[5] = 0x01;
    frame[6] = tzm1026_sfm_checksum(frame);
    assert(tzm1026_parse_ack(frame, sizeof(frame), 0x09, &ack) ==
            TZM1026_FRAME_RESERVED);
}

static void test_sfm_ack_command_mismatch_is_rejected(void)
{
    uint8_t frame[TZM1026_SFM_FRAME_SIZE];
    tzm1026_ack_t ack;
    build_sfm_ack(0x0C, 0x00, 0x2A, 0x03, frame);
    assert(tzm1026_parse_ack(frame, sizeof(frame), 0x09, &ack) ==
            TZM1026_FRAME_COMMAND);
    assert(ack.command == 0x0C);
}

static void test_sfm_truncated_frame_is_rejected(void)
{
    uint8_t frame[TZM1026_SFM_FRAME_SIZE];
    tzm1026_ack_t ack;
    build_sfm_ack(0x09, 0x00, 0x00, 0x00, frame);
    assert(tzm1026_parse_ack(frame, TZM1026_SFM_FRAME_SIZE - 1U, 0x09,
            &ack) == TZM1026_FRAME_LENGTH);
}

static void test_obsolete_ef01_frame_is_rejected(void)
{
    const uint8_t obsolete[TZM1026_SFM_FRAME_SIZE] = {
        0xEF, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x07, 0x00,
    };
    tzm1026_ack_t ack;
    assert(tzm1026_parse_ack(obsolete, sizeof(obsolete), 0x09, &ack) ==
            TZM1026_FRAME_START);
}

static void test_sfm_stream_resynchronizes_after_noise(void)
{
    const uint8_t noise[] = {0x00, 0xAA, 0xEF, 0x01};
    uint8_t frame[TZM1026_SFM_FRAME_SIZE];
    build_sfm_ack(0x09, 0x00, 0x02, 0x00, frame);
    tzm1026_stream_parser_t parser;
    tzm1026_ack_t ack;
    tzm1026_stream_parser_init(&parser);

    for (size_t index = 0; index < sizeof(noise); index++) {
        assert(tzm1026_stream_parser_push(&parser, noise[index], 0x09, &ack) ==
                TZM1026_FRAME_INCOMPLETE);
    }
    for (size_t index = 0; index < sizeof(frame) - 1U; index++) {
        assert(tzm1026_stream_parser_push(&parser, frame[index], 0x09, &ack) ==
                TZM1026_FRAME_INCOMPLETE);
    }
    assert(tzm1026_stream_parser_push(&parser, frame[7], 0x09, &ack) ==
            TZM1026_FRAME_OK);
    assert(parser.discarded_bytes == sizeof(noise));
    assert(parser.complete_frames == 1U);
    assert(ack.q2 == 0x02);
}

static void test_sfm_stream_recovers_from_false_start(void)
{
    const uint8_t stream[] = {
        0xF5, 0xAA, 0xBB,
        0xF5, 0x09, 0x00, 0x00, 0x00, 0x00, 0x09, 0xF5,
    };
    tzm1026_stream_parser_t parser;
    tzm1026_ack_t ack;
    tzm1026_stream_parser_init(&parser);
    tzm1026_frame_status_t status = TZM1026_FRAME_INCOMPLETE;
    bool saw_bad_candidate = false;
    for (size_t index = 0; index < sizeof(stream); index++) {
        status = tzm1026_stream_parser_push(&parser, stream[index], 0x09, &ack);
        if (status == TZM1026_FRAME_END) saw_bad_candidate = true;
    }
    assert(saw_bad_candidate);
    assert(status == TZM1026_FRAME_OK);
    assert(ack.command == 0x09);
    assert(parser.complete_frames == 2U);
}

static void test_sfm_stream_handles_multiple_queued_responses(void)
{
    uint8_t stale[TZM1026_SFM_FRAME_SIZE];
    uint8_t expected[TZM1026_SFM_FRAME_SIZE];
    build_sfm_ack(0xFE, 0x00, 0x00, 0x01, stale);
    build_sfm_ack(0xFD, 0x00, 0x00, 0x01, expected);
    tzm1026_stream_parser_t parser;
    tzm1026_ack_t ack;
    tzm1026_stream_parser_init(&parser);

    tzm1026_frame_status_t status = TZM1026_FRAME_INCOMPLETE;
    for (size_t index = 0; index < sizeof(stale); index++) {
        status = tzm1026_stream_parser_push(&parser, stale[index], 0xFD, &ack);
    }
    assert(status == TZM1026_FRAME_COMMAND);
    assert(ack.command == 0xFE);

    for (size_t index = 0; index < sizeof(expected); index++) {
        status = tzm1026_stream_parser_push(&parser, expected[index], 0xFD, &ack);
    }
    assert(status == TZM1026_FRAME_OK);
    assert(ack.command == 0xFD);
    assert(ack.q3 == 0x01);
    assert(parser.complete_frames == 2U);
}

static void test_valid_fast_handshake_frames(void)
{
    const uint8_t expected_fe[TZM1026_SFM_FRAME_SIZE] = {
        0xF5, 0xFE, 0x00, 0x00, 0x01, 0x00, 0xFF, 0xF5,
    };
    const uint8_t expected_fd[TZM1026_SFM_FRAME_SIZE] = {
        0xF5, 0xFD, 0x00, 0x00, 0x01, 0x00, 0xFC, 0xF5,
    };
    tzm1026_ack_t ack;
    assert(tzm1026_sfm_checksum(expected_fe) == 0xFF);
    assert(tzm1026_parse_ack(expected_fe, sizeof(expected_fe), 0xFE, &ack) ==
            TZM1026_FRAME_OK);
    assert(ack.q3 == 0x01);
    assert(tzm1026_sfm_checksum(expected_fd) == 0xFC);
    assert(tzm1026_parse_ack(expected_fd, sizeof(expected_fd), 0xFD, &ack) ==
            TZM1026_FRAME_OK);
    assert(ack.q3 == 0x01);
}

static void test_fd_zero_compatibility_is_narrow(void)
{
    uint8_t frame[TZM1026_SFM_FRAME_SIZE];
    build_sfm_ack(0xFD, 0x00, 0x00, 0x00, frame);
    assert(tzm1026_fd_zero_compat_frame_valid(frame, sizeof(frame)));
    assert(!tzm1026_fd_zero_compat_frame_valid(
            frame, TZM1026_SFM_FRAME_SIZE - 1U));

    frame[0] = 0x00;
    assert(!tzm1026_fd_zero_compat_frame_valid(frame, sizeof(frame)));
    build_sfm_ack(0xFD, 0x00, 0x00, 0x00, frame);
    frame[7] = 0x00;
    assert(!tzm1026_fd_zero_compat_frame_valid(frame, sizeof(frame)));

    build_sfm_ack(0xFD, 0x00, 0x00, 0x00, frame);
    frame[5] = 0x01;
    frame[6] = tzm1026_sfm_checksum(frame);
    assert(!tzm1026_fd_zero_compat_frame_valid(frame, sizeof(frame)));

    build_sfm_ack(0xFD, 0x00, 0x00, 0x00, frame);
    frame[6] ^= 0x01;
    assert(!tzm1026_fd_zero_compat_frame_valid(frame, sizeof(frame)));
    build_sfm_ack(0xFC, 0x00, 0x00, 0x00, frame);
    assert(!tzm1026_fd_zero_compat_frame_valid(frame, sizeof(frame)));
    build_sfm_ack(0xFD, 0x00, 0x00, 0x02, frame);
    assert(!tzm1026_fd_zero_compat_frame_valid(frame, sizeof(frame)));
    build_sfm_ack(0xFD, 0x00, 0x00, 0x01, frame);
    assert(!tzm1026_fd_zero_compat_frame_valid(frame, sizeof(frame)));
}

static void test_user_count_requires_matching_plausible_success_ack(void)
{
    tzm1026_ack_t ack = {
        .command = 0x09,
        .q1 = 0x0F,
        .q2 = 0xFF,
        .q3 = 0x00,
        .reserved = 0x00,
    };
    uint16_t count = 0;
    assert(tzm1026_decode_user_count(&ack, &count));
    assert(count == TZM1026_MAX_USER_ID);

    ack.q1 = 0x10;
    ack.q2 = 0x00;
    assert(!tzm1026_decode_user_count(&ack, &count));
    ack.q1 = 0x00;
    ack.command = 0x0C;
    assert(!tzm1026_decode_user_count(&ack, &count));
    ack.command = 0x09;
    ack.q3 = 0x01;
    assert(!tzm1026_decode_user_count(&ack, &count));
    ack.q3 = 0x00;
    ack.reserved = 0x01;
    assert(!tzm1026_decode_user_count(&ack, &count));
}

static void test_recognition_verified_semantics(void)
{
    tzm1026_ack_t ack = {
        .command = 0x0C,
        .q1 = 0x00,
        .q2 = 0x00,
        .q3 = 0x00,
        .reserved = 0x00,
    };
    tzm1026_recognition_result_t result;

    /* User ID 0x0000 is the verified NO_MATCH result. */
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_NO_MATCH);
    assert(result.user_id == 0U);
    assert(result.observed_q3 == 0x00U);

    /* Nonzero user ID plus role 1..3 is a MATCH candidate. */
    ack.q1 = 0x00;
    ack.q2 = 0x07;
    ack.q3 = 0x02;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_MATCH);
    assert(result.user_id == 0x0007U);
    assert(result.role == 0x02U);

    ack.q3 = 0x01;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_MATCH);
    ack.q3 = 0x03;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_MATCH);

    /* Q3 0x18 is the verified interrupted-acquisition result. */
    ack.q3 = 0x18;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_INTERRUPTED);

    /* 0x83 and every undefined tuple stay UNVERIFIED and denied. */
    ack.q3 = 0x83;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_UNVERIFIED);
    assert(result.observed_q3 == 0x83U);

    /* Nonzero ID with no role must never authorize on ID alone. */
    ack.q3 = 0x00;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_UNVERIFIED);

    /* Zero ID with a role is undefined. */
    ack.q1 = 0x00;
    ack.q2 = 0x00;
    ack.q3 = 0x01;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_UNVERIFIED);

    /* IDs above the supported range are undefined even with a role. */
    ack.q1 = 0xFF;
    ack.q2 = 0xFF;
    ack.q3 = 0x01;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_UNVERIFIED);

    ack.command = 0x09;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_INVALID);
    ack.command = 0x0C;
    ack.reserved = 0x01;
    assert(tzm1026_decode_recognition(&ack, &result) ==
            TZM1026_RECOGNITION_INVALID);
    assert(tzm1026_decode_recognition(NULL, &result) ==
            TZM1026_RECOGNITION_INVALID);
}

static void test_build_command_produces_documented_frames(void)
{
    uint8_t frame[TZM1026_SFM_FRAME_SIZE];

    const uint8_t expected_0d[TZM1026_SFM_FRAME_SIZE] = {
        0xF5, 0x0D, 0x00, 0x00, 0x00, 0x00, 0x0D, 0xF5,
    };
    tzm1026_build_command(TZM1026_CMD_UNUSED_USER_ID, 0x00, 0x00, 0x00, frame);
    assert(memcmp(frame, expected_0d, sizeof(frame)) == 0);

    const uint8_t expected_stage1[TZM1026_SFM_FRAME_SIZE] = {
        0xF5, 0x01, 0x01, 0x02, 0x01, 0x00, 0x03, 0xF5,
    };
    tzm1026_build_command(TZM1026_CMD_ENROLL_STAGE1, 0x01, 0x02,
            TZM1026_ENROLL_ROLE_NORMAL, frame);
    assert(memcmp(frame, expected_stage1, sizeof(frame)) == 0);

    const uint8_t expected_stage2[TZM1026_SFM_FRAME_SIZE] = {
        0xF5, 0x02, 0x00, 0x00, 0x00, 0x00, 0x02, 0xF5,
    };
    tzm1026_build_command(TZM1026_CMD_ENROLL_STAGE2, 0x00, 0x00, 0x00, frame);
    assert(memcmp(frame, expected_stage2, sizeof(frame)) == 0);

    const uint8_t expected_stage3[TZM1026_SFM_FRAME_SIZE] = {
        0xF5, 0x03, 0x00, 0x00, 0x00, 0x00, 0x03, 0xF5,
    };
    tzm1026_build_command(TZM1026_CMD_ENROLL_STAGE3, 0x00, 0x00, 0x00, frame);
    assert(memcmp(frame, expected_stage3, sizeof(frame)) == 0);
}

static void test_unused_user_id_decode_is_fail_closed(void)
{
    tzm1026_ack_t ack = {
        .command = 0x0D,
        .q1 = 0x00,
        .q2 = 0x05,
        .q3 = 0x00,
        .reserved = 0x00,
    };
    uint16_t user_id = 0;
    assert(tzm1026_decode_unused_user_id(&ack, &user_id));
    assert(user_id == 0x0005U);

    ack.q1 = 0x0F;
    ack.q2 = 0xFF;
    assert(tzm1026_decode_unused_user_id(&ack, &user_id));
    assert(user_id == TZM1026_MAX_USER_ID);

    /* Zero and out-of-range IDs must be rejected. */
    ack.q1 = 0x00;
    ack.q2 = 0x00;
    assert(!tzm1026_decode_unused_user_id(&ack, &user_id));
    ack.q1 = 0x10;
    ack.q2 = 0x00;
    assert(!tzm1026_decode_unused_user_id(&ack, &user_id));

    ack.q1 = 0x00;
    ack.q2 = 0x05;
    ack.q3 = 0x01;
    assert(!tzm1026_decode_unused_user_id(&ack, &user_id));
    ack.q3 = 0x00;
    ack.command = 0x09;
    assert(!tzm1026_decode_unused_user_id(&ack, &user_id));
    ack.command = 0x0D;
    ack.reserved = 0x01;
    assert(!tzm1026_decode_unused_user_id(&ack, &user_id));
    assert(!tzm1026_decode_unused_user_id(NULL, &user_id));
}

static void test_ack_status_mapping_fails_closed(void)
{
    assert(tzm1026_map_ack_status(0x00) == TZM1026_OP_SUCCESS);
    assert(tzm1026_map_ack_status(0x01) == TZM1026_OP_FAIL);
    assert(tzm1026_map_ack_status(0x04) == TZM1026_OP_DB_FULL);
    assert(tzm1026_map_ack_status(0x05) == TZM1026_OP_NO_USER);
    assert(tzm1026_map_ack_status(0x06) == TZM1026_OP_DUPLICATE);
    assert(tzm1026_map_ack_status(0x07) == TZM1026_OP_DUPLICATE);
    assert(tzm1026_map_ack_status(0x08) == TZM1026_OP_TIMEOUT);
    assert(tzm1026_map_ack_status(0x0A) == TZM1026_OP_HARDWARE_ERROR);
    assert(tzm1026_map_ack_status(0x10) == TZM1026_OP_IMAGE_ERROR);
    assert(tzm1026_map_ack_status(0x11) == TZM1026_OP_ALGORITHM_FAIL);
    assert(tzm1026_map_ack_status(0x12) == TZM1026_OP_HOMOLOGY_FAIL);
    assert(tzm1026_map_ack_status(0x18) == TZM1026_OP_INTERRUPTED);
    assert(tzm1026_map_ack_status(0x83) == TZM1026_OP_UNDEFINED);
    assert(tzm1026_map_ack_status(0x55) == TZM1026_OP_UNDEFINED);
}

static void test_enroll_stage_ack_decode(void)
{
    tzm1026_ack_t ack = {
        .command = TZM1026_CMD_ENROLL_STAGE1,
        .q1 = 0x00,
        .q2 = 0x00,
        .q3 = 0x00,
        .reserved = 0x00,
    };
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE1,
            0x0023U) == TZM1026_OP_SUCCESS);

    /* Wrong command for the stage fails closed. */
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE2,
            0x0023U) == TZM1026_OP_UNDEFINED);

    /* Documented failures map to their statuses. */
    ack.q3 = 0x04;
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE1,
            0x0023U) == TZM1026_OP_DB_FULL);
    ack.q3 = 0x06;
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE1,
            0x0023U) == TZM1026_OP_DUPLICATE);
    ack.q3 = 0x08;
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE1,
            0x0023U) == TZM1026_OP_TIMEOUT);
    ack.q3 = 0x18;
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE1,
            0x0023U) == TZM1026_OP_INTERRUPTED);
    ack.q3 = 0x83;
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE1,
            0x0023U) == TZM1026_OP_UNDEFINED);

    /* Final stage success must echo the selected user ID. */
    ack.command = TZM1026_CMD_ENROLL_STAGE3;
    ack.q1 = 0x00;
    ack.q2 = 0x23;
    ack.q3 = 0x00;
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE3,
            0x0023U) == TZM1026_OP_SUCCESS);
    ack.q2 = 0x24;
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE3,
            0x0023U) == TZM1026_OP_UNDEFINED);

    ack.q2 = 0x23;
    ack.reserved = 0x01;
    assert(tzm1026_decode_enroll_stage(&ack, TZM1026_CMD_ENROLL_STAGE3,
            0x0023U) == TZM1026_OP_UNDEFINED);
    assert(tzm1026_decode_enroll_stage(NULL, TZM1026_CMD_ENROLL_STAGE1,
            0x0023U) == TZM1026_OP_UNDEFINED);
    /* Non-enrollment commands are not valid stages. */
    ack.reserved = 0x00;
    ack.command = 0x09;
    assert(tzm1026_decode_enroll_stage(&ack, 0x09, 0x0023U) ==
            TZM1026_OP_UNDEFINED);
}

static void test_delete_ack_decode(void)
{
    tzm1026_ack_t ack = {
        .command = TZM1026_CMD_DELETE_USER,
        .q1 = 0x00,
        .q2 = 0x00,
        .q3 = 0x00,
        .reserved = 0x00,
    };
    assert(tzm1026_decode_delete_ack(&ack) == TZM1026_OP_SUCCESS);
    ack.q3 = 0x05;
    assert(tzm1026_decode_delete_ack(&ack) == TZM1026_OP_NO_USER);
    ack.q3 = 0x83;
    assert(tzm1026_decode_delete_ack(&ack) == TZM1026_OP_UNDEFINED);
    ack.q3 = 0x00;
    ack.command = 0x09;
    assert(tzm1026_decode_delete_ack(&ack) == TZM1026_OP_UNDEFINED);
    ack.command = TZM1026_CMD_DELETE_USER;
    ack.reserved = 0x01;
    assert(tzm1026_decode_delete_ack(&ack) == TZM1026_OP_UNDEFINED);
    assert(tzm1026_decode_delete_ack(NULL) == TZM1026_OP_UNDEFINED);
}

static void test_rc522_uid_validation(void)
{
    uint8_t cascade_uid[] = {0xDE, 0xAD, 0xBE, 0xEF, 0x22};
    assert(mfrc522_uid_bcc_valid(cascade_uid));
    cascade_uid[4] ^= 0x01;
    assert(!mfrc522_uid_bcc_valid(cascade_uid));

    uint8_t select_data[] = {0x93, 0x70, 0xDE, 0xAD, 0xBE, 0xEF, 0x22};
    uint16_t crc = mfrc522_crc_a(select_data, sizeof(select_data));
    uint8_t encoded_crc[] = {(uint8_t)crc, (uint8_t)(crc >> 8)};
    assert(mfrc522_crc_a_valid(select_data, sizeof(select_data), encoded_crc));
}

int main(void)
{
    test_unknown_card_never_unlocks();
    test_valid_credential_unlocks();
    test_missing_hardware_never_unlocks();
    test_valid_f5_frames_are_accepted();
    test_sfm_checksum_error_is_rejected();
    test_sfm_framing_errors_are_rejected();
    test_sfm_ack_command_mismatch_is_rejected();
    test_sfm_truncated_frame_is_rejected();
    test_obsolete_ef01_frame_is_rejected();
    test_sfm_stream_resynchronizes_after_noise();
    test_sfm_stream_recovers_from_false_start();
    test_sfm_stream_handles_multiple_queued_responses();
    test_valid_fast_handshake_frames();
    test_fd_zero_compatibility_is_narrow();
    test_user_count_requires_matching_plausible_success_ack();
    test_recognition_verified_semantics();
    test_build_command_produces_documented_frames();
    test_unused_user_id_decode_is_fail_closed();
    test_ack_status_mapping_fails_closed();
    test_enroll_stage_ack_decode();
    test_delete_ack_decode();
    test_rc522_uid_validation();
    puts("access_security_tests: all tests passed");
    return 0;
}
