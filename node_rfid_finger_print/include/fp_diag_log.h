#ifndef FP_DIAG_LOG_H
#define FP_DIAG_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Bounded fingerprint diagnostic ring buffer.
 *
 * Pure: no NVS, no clock, no ESP logging. The caller supplies timestamps and
 * owns persistence, so the ring semantics, the fixed-width serialization used
 * for the NVS blob, and the text rendering used for the serial dump are all
 * host-testable.
 *
 * Every record is one completed TZM1026 UART transaction attempt. This module
 * is observation only: nothing here may influence an authorization decision,
 * and no credential material (hash, PIN, UID) is ever stored -- only the
 * module's own protocol bytes, which are already emitted by the existing
 * CONFIG_ACCESS_TZM1026_HEX_LOG path.
 */

#define FP_DIAG_RAW_BYTES 8U
#define FP_DIAG_CAPACITY 64U

/* Fixed wire layout; see fp_diag_log.c. Changing either constant requires a
 * version bump so a stale NVS blob is rejected instead of misparsed. */
#define FP_DIAG_WIRE_VERSION 1U
#define FP_DIAG_RECORD_WIRE_SIZE 32U
#define FP_DIAG_HEADER_WIRE_SIZE 16U
#define FP_DIAG_BLOB_SIZE \
    (FP_DIAG_HEADER_WIRE_SIZE + (FP_DIAG_CAPACITY * FP_DIAG_RECORD_WIRE_SIZE))

/* One rendered line fits comfortably inside an ESP_LOGI argument. */
#define FP_DIAG_LINE_SIZE 176U

/* A record is written while the transaction is still in flight, so the
 * caller's decoded verdict is patched in afterwards. Until then it reads as
 * pending and renders as such. */
#define FP_DIAG_SCAN_STATUS_PENDING ((int8_t)-128)

/*
 * Mirrors sfm_rx_status_t in tzm1026.h. Kept as a plain uint8_t in the record
 * so the wire format does not depend on enum width.
 */
typedef struct {
    uint32_t sequence;    /* monotonic across reboots */
    uint32_t uptime_ms;   /* ms since the boot identified by boot_id */
    uint16_t boot_id;     /* increments once per power-on */
    uint16_t user_id;     /* decoded Q1<<8|Q2, 0 when not applicable */
    uint16_t duration_ms; /* TX start to ACK/timeout */
    uint8_t command;      /* 0x0C, 0x09, 0x01..0x03, 0xFE, ... */
    uint8_t attempt;      /* 1-based retry index inside one finger touch */
    int8_t scan_status;   /* tzm1026_scan_status_t, or PENDING */
    uint8_t rx_status;    /* sfm_rx_status_t */
    uint8_t q1;
    uint8_t q2;
    uint8_t q3;
    uint8_t touch_level;  /* raw TOUCH_OUT level at command time */
    uint8_t raw_length;   /* valid bytes in raw[] */
    uint8_t raw[FP_DIAG_RAW_BYTES];
} fp_diag_record_t;

typedef struct {
    fp_diag_record_t records[FP_DIAG_CAPACITY];
    uint32_t next_sequence;
    uint16_t boot_id;
    uint16_t count; /* valid records, <= FP_DIAG_CAPACITY */
    uint16_t head;  /* next write index */
    uint16_t dirty; /* records added since the last fp_diag_log_mark_persisted */
} fp_diag_log_t;

/* Clears every record and starts a new boot generation. */
void fp_diag_log_init(fp_diag_log_t *log, uint16_t boot_id);

/*
 * Appends one record, overwriting the oldest once full. sequence, boot_id and
 * the pending scan status are assigned here; every other field is taken from
 * the caller.
 */
void fp_diag_log_record(fp_diag_log_t *log, const fp_diag_record_t *record);

/*
 * Patches the caller's verdict onto the most recent record, but only when that
 * record came from `expect_command` and is still pending. A scan that returns
 * before sending anything (no finger on the platen, driver not ready) leaves no
 * record behind, so without this guard its verdict would be stamped onto an
 * unrelated earlier transaction. Returns whether the patch applied.
 */
bool fp_diag_log_set_last_scan_status(fp_diag_log_t *log, uint8_t expect_command,
                                      int8_t scan_status);

size_t fp_diag_log_count(const fp_diag_log_t *log);

/* index 0 is the oldest retained record. NULL when out of range. */
const fp_diag_record_t *fp_diag_log_at(const fp_diag_log_t *log, size_t index);

uint16_t fp_diag_log_dirty(const fp_diag_log_t *log);
void fp_diag_log_mark_persisted(fp_diag_log_t *log);

/*
 * Renders one record as a single greppable line. Always NUL-terminates when
 * out_size > 0; returns false when the line had to be truncated.
 */
bool fp_diag_log_format(const fp_diag_record_t *record, char *out,
                        size_t out_size);

const char *fp_diag_rx_status_name(uint8_t rx_status);
const char *fp_diag_scan_status_name(int8_t scan_status);

/*
 * Fixed-width little-endian serialization for the NVS blob. Both directions
 * validate the magic, version and capacity, so a blob written by a different
 * firmware revision is rejected rather than misparsed.
 */
bool fp_diag_log_serialize(const fp_diag_log_t *log, uint8_t *out,
                           size_t out_size);
bool fp_diag_log_deserialize(fp_diag_log_t *log, const uint8_t *in,
                             size_t in_size);

#endif /* FP_DIAG_LOG_H */
