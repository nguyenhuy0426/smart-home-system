#ifndef TZM1026_PROTOCOL_H
#define TZM1026_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TZM1026_SFM_FRAME_SIZE 8U
#define TZM1026_SFM_FRAME_MARKER 0xF5U
#define TZM1026_MAX_USER_ID 0x0FFFU

/* Operator-verified TZM1026M command bytes (2026-07-19 protocol note in
 * docs/TM1026M_SERIAL_EVIDENCE.md). */
#define TZM1026_CMD_ENROLL_STAGE1 0x01U
#define TZM1026_CMD_ENROLL_STAGE2 0x02U
#define TZM1026_CMD_ENROLL_STAGE3 0x03U
#define TZM1026_CMD_DELETE_USER 0x04U
#define TZM1026_CMD_USER_COUNT 0x09U
#define TZM1026_CMD_RECOGNIZE 0x0CU
#define TZM1026_CMD_UNUSED_USER_ID 0x0DU
#define TZM1026_ENROLL_ROLE_NORMAL 0x01U

typedef enum {
    TZM1026_FRAME_OK = 0,
    TZM1026_FRAME_INCOMPLETE = 1,
    TZM1026_FRAME_NULL = -1,
    TZM1026_FRAME_LENGTH = -2,
    TZM1026_FRAME_START = -3,
    TZM1026_FRAME_END = -4,
    TZM1026_FRAME_RESERVED = -5,
    TZM1026_FRAME_CHECKSUM = -6,
    TZM1026_FRAME_COMMAND = -7,
} tzm1026_frame_status_t;

typedef struct {
    uint8_t command;
    uint8_t q1;
    uint8_t q2;
    uint8_t q3;
    uint8_t reserved;
} tzm1026_ack_t;

typedef struct {
    uint8_t frame[TZM1026_SFM_FRAME_SIZE];
    uint8_t last_frame[TZM1026_SFM_FRAME_SIZE];
    size_t frame_length;
    size_t discarded_bytes;
    size_t complete_frames;
} tzm1026_stream_parser_t;

/*
 * Documented SFM F5-family operation results plus runner-produced local
 * failures. Every value the module could return that is not listed here
 * decodes to TZM1026_OP_UNDEFINED and fails closed; a mislabeled documented
 * code can only affect display/log wording, never authorization.
 */
typedef enum {
    TZM1026_OP_SUCCESS = 0,
    TZM1026_OP_FAIL,
    TZM1026_OP_DB_FULL,
    TZM1026_OP_NO_USER,
    TZM1026_OP_DUPLICATE,
    TZM1026_OP_TIMEOUT,
    TZM1026_OP_HARDWARE_ERROR,
    TZM1026_OP_IMAGE_ERROR,
    TZM1026_OP_ALGORITHM_FAIL,
    TZM1026_OP_HOMOLOGY_FAIL,
    TZM1026_OP_INTERRUPTED,
    TZM1026_OP_UNDEFINED,
    TZM1026_OP_COMM_TIMEOUT,
    TZM1026_OP_COMM_ERROR,
    TZM1026_OP_TOUCH_TIMEOUT,
} tzm1026_op_status_t;

typedef enum {
    TZM1026_RECOGNITION_INVALID = -1,
    TZM1026_RECOGNITION_UNVERIFIED = 0,
    TZM1026_RECOGNITION_NO_MATCH = 1,
    TZM1026_RECOGNITION_MATCH = 2,
    TZM1026_RECOGNITION_INTERRUPTED = 3,
} tzm1026_recognition_semantics_t;

typedef struct {
    uint16_t user_id;
    uint8_t role;
    uint8_t observed_q3;
} tzm1026_recognition_result_t;

uint8_t tzm1026_sfm_checksum(const uint8_t frame[TZM1026_SFM_FRAME_SIZE]);
tzm1026_frame_status_t tzm1026_parse_frame(const uint8_t *frame,
                                           size_t frame_length,
                                           tzm1026_ack_t *out_ack);
tzm1026_frame_status_t tzm1026_parse_ack(const uint8_t *frame,
                                         size_t frame_length,
                                         uint8_t expected_command,
                                         tzm1026_ack_t *out_ack);
bool tzm1026_fd_zero_compat_frame_valid(const uint8_t *frame,
                                        size_t frame_length);
bool tzm1026_decode_user_count(const tzm1026_ack_t *ack,
                               uint16_t *out_user_count);
void tzm1026_build_command(uint8_t command, uint8_t p1, uint8_t p2, uint8_t p3,
                           uint8_t out_frame[TZM1026_SFM_FRAME_SIZE]);
tzm1026_op_status_t tzm1026_map_ack_status(uint8_t q3);
bool tzm1026_decode_unused_user_id(const tzm1026_ack_t *ack,
                                   uint16_t *out_user_id);
tzm1026_op_status_t tzm1026_decode_enroll_stage(const tzm1026_ack_t *ack,
                                                uint8_t stage_command,
                                                uint16_t selected_user_id);
tzm1026_op_status_t tzm1026_decode_delete_ack(const tzm1026_ack_t *ack);
tzm1026_recognition_semantics_t tzm1026_decode_recognition(
        const tzm1026_ack_t *ack, tzm1026_recognition_result_t *out_result);
void tzm1026_stream_parser_init(tzm1026_stream_parser_t *parser);
tzm1026_frame_status_t tzm1026_stream_parser_push(
        tzm1026_stream_parser_t *parser, uint8_t byte,
        uint8_t expected_command, tzm1026_ack_t *out_ack);

#endif
