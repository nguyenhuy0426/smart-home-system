#include "fp_diag_log.h"
#include "tzm1026.h"

#include <stdio.h>
#include <string.h>

/*
 * Wire layout, little-endian, no implicit padding. Every field is written and
 * read by explicit offset so the blob is identical on the host test build and
 * on the target, whatever the compiler does to the in-memory struct.
 *
 * Header (16 bytes)
 *   0..3   magic "FPD1"
 *   4      version
 *   5      reserved (0)
 *   6..7   capacity
 *   8..9   count
 *   10..11 head
 *   12..15 next_sequence
 *
 * Record (32 bytes)
 *   0..3   sequence      14  command
 *   4..7   uptime_ms     15  attempt
 *   8..9   boot_id       16  scan_status
 *   10..11 user_id       17  rx_status
 *   12..13 duration_ms   18  q1   19 q2   20 q3
 *                        21  touch_level
 *                        22  raw_length
 *                        23  reserved (0)
 *   24..31 raw[8]
 */
static const uint8_t FP_DIAG_MAGIC[4] = {'F', 'P', 'D', '1'};

static void put_u16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)(value & 0xFFU);
    out[1] = (uint8_t)((value >> 8) & 0xFFU);
}

static void put_u32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value & 0xFFU);
    out[1] = (uint8_t)((value >> 8) & 0xFFU);
    out[2] = (uint8_t)((value >> 16) & 0xFFU);
    out[3] = (uint8_t)((value >> 24) & 0xFFU);
}

static uint16_t get_u16(const uint8_t *in)
{
    return (uint16_t)((uint16_t)in[0] | ((uint16_t)in[1] << 8));
}

static uint32_t get_u32(const uint8_t *in)
{
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) |
            ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
}

void fp_diag_log_init(fp_diag_log_t *log, uint16_t boot_id)
{
    if (log == NULL) return;
    memset(log, 0, sizeof(*log));
    log->boot_id = boot_id;
    log->next_sequence = 1U;
}

void fp_diag_log_record(fp_diag_log_t *log, const fp_diag_record_t *record)
{
    if (log == NULL || record == NULL) return;

    fp_diag_record_t *slot = &log->records[log->head];
    *slot = *record;
    slot->sequence = log->next_sequence;
    slot->boot_id = log->boot_id;
    slot->scan_status = FP_DIAG_SCAN_STATUS_PENDING;
    if (slot->raw_length > FP_DIAG_RAW_BYTES) {
        slot->raw_length = FP_DIAG_RAW_BYTES;
    }

    log->next_sequence++;
    /* Sequence 0 is reserved for "never written" so the dump can never show a
     * zeroed slot as a real transaction. */
    if (log->next_sequence == 0U) log->next_sequence = 1U;

    log->head = (uint16_t)((log->head + 1U) % FP_DIAG_CAPACITY);
    if (log->count < FP_DIAG_CAPACITY) log->count++;
    if (log->dirty < FP_DIAG_CAPACITY) log->dirty++;
}

bool fp_diag_log_set_last_scan_status(fp_diag_log_t *log, uint8_t expect_command,
                                      int8_t scan_status)
{
    if (log == NULL || log->count == 0U) return false;
    uint16_t last = (uint16_t)((log->head + FP_DIAG_CAPACITY - 1U) %
            FP_DIAG_CAPACITY);
    fp_diag_record_t *slot = &log->records[last];
    if (slot->command != expect_command ||
            slot->scan_status != FP_DIAG_SCAN_STATUS_PENDING) {
        return false;
    }
    slot->scan_status = scan_status;
    return true;
}

size_t fp_diag_log_count(const fp_diag_log_t *log)
{
    return log == NULL ? 0U : (size_t)log->count;
}

const fp_diag_record_t *fp_diag_log_at(const fp_diag_log_t *log, size_t index)
{
    if (log == NULL || index >= (size_t)log->count) return NULL;
    /* Oldest first: a full ring starts at head, a partial one starts at 0. */
    size_t oldest = log->count == FP_DIAG_CAPACITY ? (size_t)log->head : 0U;
    return &log->records[(oldest + index) % FP_DIAG_CAPACITY];
}

uint16_t fp_diag_log_dirty(const fp_diag_log_t *log)
{
    return log == NULL ? 0U : log->dirty;
}

void fp_diag_log_mark_persisted(fp_diag_log_t *log)
{
    if (log != NULL) log->dirty = 0U;
}

const char *fp_diag_rx_status_name(uint8_t rx_status)
{
    switch (rx_status) {
    case SFM_RX_COMPLETE: return "VALID_ACK";
    case SFM_RX_NO_BYTES: return "NO_BYTES";
    case SFM_RX_PARTIAL: return "PARTIAL_FRAME";
    case SFM_RX_BAD_START: return "BAD_START";
    case SFM_RX_BAD_END: return "BAD_END";
    case SFM_RX_BAD_RESERVED: return "BAD_RESERVED";
    case SFM_RX_BAD_CHECKSUM: return "BAD_CHECKSUM";
    case SFM_RX_WRONG_COMMAND: return "WRONG_ACK_COMMAND";
    case SFM_RX_UART_ERROR: return "UART_RX_ERROR";
    default: return "UNKNOWN_RX";
    }
}

const char *fp_diag_scan_status_name(int8_t scan_status)
{
    if (scan_status == FP_DIAG_SCAN_STATUS_PENDING) return "PENDING";
    switch ((tzm1026_scan_status_t)scan_status) {
    case TZM1026_SCAN_NO_FINGER: return "NO_FINGER";
    case TZM1026_SCAN_MATCH: return "MATCH";
    case TZM1026_SCAN_NO_MATCH: return "NO_MATCH";
    case TZM1026_SCAN_TIMEOUT: return "TIMEOUT";
    case TZM1026_SCAN_MALFORMED: return "MALFORMED";
    case TZM1026_SCAN_HARDWARE_ERROR: return "HARDWARE_ERROR";
    case TZM1026_SCAN_MODULE_ERROR: return "MODULE_ERROR";
    case TZM1026_SCAN_UNVERIFIED: return "UNVERIFIED";
    default: return "OTHER";
    }
}

bool fp_diag_log_format(const fp_diag_record_t *record, char *out,
                        size_t out_size)
{
    if (out == NULL || out_size == 0U) return false;
    out[0] = '\0';
    if (record == NULL) return false;

    int written = snprintf(out, out_size,
            "FPDIAG seq=%lu boot=%u t=%lu try=%u cmd=0x%02X touch=%u dur=%u "
            "rx=%s scan=%s Q=%02X/%02X/%02X uid=%u raw=",
            (unsigned long)record->sequence, (unsigned)record->boot_id,
            (unsigned long)record->uptime_ms, (unsigned)record->attempt,
            (unsigned)record->command, (unsigned)record->touch_level,
            (unsigned)record->duration_ms,
            fp_diag_rx_status_name(record->rx_status),
            fp_diag_scan_status_name(record->scan_status),
            (unsigned)record->q1, (unsigned)record->q2, (unsigned)record->q3,
            (unsigned)record->user_id);
    if (written < 0 || (size_t)written >= out_size) return false;

    size_t offset = (size_t)written;
    uint8_t raw_length = record->raw_length > FP_DIAG_RAW_BYTES
            ? FP_DIAG_RAW_BYTES : record->raw_length;
    if (raw_length == 0U) {
        int none = snprintf(out + offset, out_size - offset, "<none>");
        return none >= 0 && (size_t)none < out_size - offset;
    }
    for (uint8_t index = 0; index < raw_length; index++) {
        int byte_written = snprintf(out + offset, out_size - offset, "%02X",
                record->raw[index]);
        if (byte_written < 0 || (size_t)byte_written >= out_size - offset) {
            return false;
        }
        offset += (size_t)byte_written;
    }
    return true;
}

bool fp_diag_log_serialize(const fp_diag_log_t *log, uint8_t *out,
                           size_t out_size)
{
    if (log == NULL || out == NULL || out_size < FP_DIAG_BLOB_SIZE) {
        return false;
    }
    memset(out, 0, FP_DIAG_BLOB_SIZE);
    memcpy(out, FP_DIAG_MAGIC, sizeof(FP_DIAG_MAGIC));
    out[4] = FP_DIAG_WIRE_VERSION;
    out[5] = 0U;
    put_u16(out + 6, (uint16_t)FP_DIAG_CAPACITY);
    put_u16(out + 8, log->count);
    put_u16(out + 10, log->head);
    put_u32(out + 12, log->next_sequence);

    for (size_t index = 0; index < FP_DIAG_CAPACITY; index++) {
        const fp_diag_record_t *record = &log->records[index];
        uint8_t *slot = out + FP_DIAG_HEADER_WIRE_SIZE +
                (index * FP_DIAG_RECORD_WIRE_SIZE);
        put_u32(slot + 0, record->sequence);
        put_u32(slot + 4, record->uptime_ms);
        put_u16(slot + 8, record->boot_id);
        put_u16(slot + 10, record->user_id);
        put_u16(slot + 12, record->duration_ms);
        slot[14] = record->command;
        slot[15] = record->attempt;
        slot[16] = (uint8_t)record->scan_status;
        slot[17] = record->rx_status;
        slot[18] = record->q1;
        slot[19] = record->q2;
        slot[20] = record->q3;
        slot[21] = record->touch_level;
        slot[22] = record->raw_length > FP_DIAG_RAW_BYTES
                ? FP_DIAG_RAW_BYTES : record->raw_length;
        slot[23] = 0U;
        memcpy(slot + 24, record->raw, FP_DIAG_RAW_BYTES);
    }
    return true;
}

bool fp_diag_log_deserialize(fp_diag_log_t *log, const uint8_t *in,
                             size_t in_size)
{
    if (log == NULL || in == NULL || in_size < FP_DIAG_BLOB_SIZE) return false;
    if (memcmp(in, FP_DIAG_MAGIC, sizeof(FP_DIAG_MAGIC)) != 0) return false;
    if (in[4] != FP_DIAG_WIRE_VERSION) return false;
    if (get_u16(in + 6) != (uint16_t)FP_DIAG_CAPACITY) return false;

    uint16_t count = get_u16(in + 8);
    uint16_t head = get_u16(in + 10);
    if (count > FP_DIAG_CAPACITY || head >= FP_DIAG_CAPACITY) return false;

    memset(log, 0, sizeof(*log));
    log->count = count;
    log->head = head;
    log->next_sequence = get_u32(in + 12);
    if (log->next_sequence == 0U) log->next_sequence = 1U;

    for (size_t index = 0; index < FP_DIAG_CAPACITY; index++) {
        fp_diag_record_t *record = &log->records[index];
        const uint8_t *slot = in + FP_DIAG_HEADER_WIRE_SIZE +
                (index * FP_DIAG_RECORD_WIRE_SIZE);
        record->sequence = get_u32(slot + 0);
        record->uptime_ms = get_u32(slot + 4);
        record->boot_id = get_u16(slot + 8);
        record->user_id = get_u16(slot + 10);
        record->duration_ms = get_u16(slot + 12);
        record->command = slot[14];
        record->attempt = slot[15];
        record->scan_status = (int8_t)slot[16];
        record->rx_status = slot[17];
        record->q1 = slot[18];
        record->q2 = slot[19];
        record->q3 = slot[20];
        record->touch_level = slot[21];
        record->raw_length = slot[22] > FP_DIAG_RAW_BYTES
                ? FP_DIAG_RAW_BYTES : slot[22];
        memcpy(record->raw, slot + 24, FP_DIAG_RAW_BYTES);
    }
    return true;
}
