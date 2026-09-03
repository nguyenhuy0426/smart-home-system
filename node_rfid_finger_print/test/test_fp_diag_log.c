/*
 * Host tests for the fingerprint diagnostic ring.
 *
 * The ring is the only place the field data from a failing scan survives, so
 * the properties that matter are: nothing overwrites a record that has not
 * been read yet in the wrong order, a stale or corrupt NVS blob is rejected
 * rather than misparsed, and the rendered line never truncates for any input.
 */
#include "fp_diag_log.h"
#include "tzm1026.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static fp_diag_record_t make_record(uint8_t command, uint8_t attempt,
                                    uint8_t rx_status)
{
    fp_diag_record_t record;
    memset(&record, 0, sizeof(record));
    record.command = command;
    record.attempt = attempt;
    record.rx_status = rx_status;
    record.uptime_ms = 1000U * attempt;
    record.duration_ms = 300U;
    record.raw_length = 8U;
    for (uint8_t index = 0; index < 8U; index++) record.raw[index] = index;
    return record;
}

static void test_init_starts_empty(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 7U);
    assert(fp_diag_log_count(&log) == 0);
    assert(fp_diag_log_at(&log, 0) == NULL);
    assert(fp_diag_log_dirty(&log) == 0);
}

static void test_records_are_sequenced_and_stamped(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 42U);

    fp_diag_record_t record = make_record(0x0CU, 1U, SFM_RX_COMPLETE);
    /* Caller-supplied sequence and boot id must be ignored, not trusted. */
    record.sequence = 999U;
    record.boot_id = 1U;
    fp_diag_log_record(&log, &record);

    const fp_diag_record_t *stored = fp_diag_log_at(&log, 0);
    assert(stored != NULL);
    assert(stored->sequence == 1U);
    assert(stored->boot_id == 42U);
    assert(stored->command == 0x0CU);
    /* Written mid-transaction: the verdict is not known yet. */
    assert(stored->scan_status == FP_DIAG_SCAN_STATUS_PENDING);

    fp_diag_log_record(&log, &record);
    assert(fp_diag_log_at(&log, 1)->sequence == 2U);
    assert(fp_diag_log_count(&log) == 2);
}

static void test_scan_status_patches_only_the_newest(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 1U);

    fp_diag_record_t record = make_record(0x0CU, 1U, SFM_RX_COMPLETE);
    fp_diag_log_record(&log, &record);
    fp_diag_log_record(&log, &record);
    assert(fp_diag_log_set_last_scan_status(&log, 0x0CU,
            (int8_t)TZM1026_SCAN_UNVERIFIED));

    assert(fp_diag_log_at(&log, 0)->scan_status == FP_DIAG_SCAN_STATUS_PENDING);
    assert(fp_diag_log_at(&log, 1)->scan_status ==
            (int8_t)TZM1026_SCAN_UNVERIFIED);

    /* An empty log must absorb a stray patch without writing anywhere. */
    fp_diag_log_t empty;
    fp_diag_log_init(&empty, 1U);
    assert(!fp_diag_log_set_last_scan_status(&empty, 0x0CU,
            (int8_t)TZM1026_SCAN_MATCH));
    assert(fp_diag_log_count(&empty) == 0);
}

static void test_scan_status_is_dropped_when_no_frame_was_sent(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 1U);

    /* A maintenance query, then a scan that saw no finger and never reached
     * the wire. Its NO_FINGER verdict must not land on the 0x09 record. */
    fp_diag_record_t count_query = make_record(0x09U, 0U, SFM_RX_COMPLETE);
    fp_diag_log_record(&log, &count_query);
    assert(!fp_diag_log_set_last_scan_status(&log, 0x0CU,
            (int8_t)TZM1026_SCAN_NO_FINGER));
    assert(fp_diag_log_at(&log, 0)->scan_status == FP_DIAG_SCAN_STATUS_PENDING);

    /* Nor may a second attempt that never transmitted overwrite the verdict
     * already recorded for the first attempt of the same touch. */
    fp_diag_record_t scan = make_record(0x0CU, 1U, SFM_RX_COMPLETE);
    fp_diag_log_record(&log, &scan);
    assert(fp_diag_log_set_last_scan_status(&log, 0x0CU,
            (int8_t)TZM1026_SCAN_UNVERIFIED));
    assert(!fp_diag_log_set_last_scan_status(&log, 0x0CU,
            (int8_t)TZM1026_SCAN_NO_FINGER));
    assert(fp_diag_log_at(&log, 1)->scan_status ==
            (int8_t)TZM1026_SCAN_UNVERIFIED);
}

static void test_ring_overwrites_oldest_and_keeps_order(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 1U);

    const size_t total = FP_DIAG_CAPACITY + 5U;
    for (size_t index = 0; index < total; index++) {
        fp_diag_record_t record = make_record(0x0CU,
                (uint8_t)((index % 3U) + 1U), SFM_RX_COMPLETE);
        record.user_id = (uint16_t)index;
        fp_diag_log_record(&log, &record);
    }

    assert(fp_diag_log_count(&log) == FP_DIAG_CAPACITY);
    /* index 0 is the oldest survivor, and sequences must be contiguous. */
    const fp_diag_record_t *oldest = fp_diag_log_at(&log, 0);
    assert(oldest->user_id == (uint16_t)(total - FP_DIAG_CAPACITY));
    for (size_t index = 1; index < FP_DIAG_CAPACITY; index++) {
        const fp_diag_record_t *previous = fp_diag_log_at(&log, index - 1U);
        const fp_diag_record_t *current = fp_diag_log_at(&log, index);
        assert(current->sequence == previous->sequence + 1U);
        assert(current->user_id == (uint16_t)(previous->user_id + 1U));
    }
    assert(fp_diag_log_at(&log, FP_DIAG_CAPACITY) == NULL);
}

static void test_dirty_tracking(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 1U);
    fp_diag_record_t record = make_record(0x09U, 0U, SFM_RX_COMPLETE);

    for (size_t index = 0; index < 5U; index++) fp_diag_log_record(&log, &record);
    assert(fp_diag_log_dirty(&log) == 5U);
    fp_diag_log_mark_persisted(&log);
    assert(fp_diag_log_dirty(&log) == 0U);
    fp_diag_log_record(&log, &record);
    assert(fp_diag_log_dirty(&log) == 1U);

    /* Dirty is a flush trigger, not an index: it must saturate, not wrap. */
    fp_diag_log_mark_persisted(&log);
    for (size_t index = 0; index < FP_DIAG_CAPACITY * 3U; index++) {
        fp_diag_log_record(&log, &record);
    }
    assert(fp_diag_log_dirty(&log) == FP_DIAG_CAPACITY);
}

static void test_serialize_roundtrip_preserves_every_field(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 9U);
    for (size_t index = 0; index < FP_DIAG_CAPACITY + 3U; index++) {
        fp_diag_record_t record = make_record(0x0CU, (uint8_t)(index % 4U),
                (uint8_t)(index % 9U));
        record.user_id = (uint16_t)(index * 7U);
        record.duration_ms = (uint16_t)(index * 13U);
        record.q1 = (uint8_t)index;
        record.q2 = (uint8_t)(index + 1U);
        record.q3 = 0x83U;
        record.touch_level = (uint8_t)(index & 1U);
        fp_diag_log_record(&log, &record);
    }
    (void)fp_diag_log_set_last_scan_status(&log, 0x0CU,
            (int8_t)TZM1026_SCAN_UNVERIFIED);

    uint8_t blob[FP_DIAG_BLOB_SIZE];
    assert(fp_diag_log_serialize(&log, blob, sizeof(blob)));

    fp_diag_log_t restored;
    assert(fp_diag_log_deserialize(&restored, blob, sizeof(blob)));
    assert(fp_diag_log_count(&restored) == fp_diag_log_count(&log));

    for (size_t index = 0; index < fp_diag_log_count(&log); index++) {
        const fp_diag_record_t *before = fp_diag_log_at(&log, index);
        const fp_diag_record_t *after = fp_diag_log_at(&restored, index);
        assert(after != NULL);
        assert(before->sequence == after->sequence);
        assert(before->uptime_ms == after->uptime_ms);
        assert(before->boot_id == after->boot_id);
        assert(before->user_id == after->user_id);
        assert(before->duration_ms == after->duration_ms);
        assert(before->command == after->command);
        assert(before->attempt == after->attempt);
        assert(before->scan_status == after->scan_status);
        assert(before->rx_status == after->rx_status);
        assert(before->q1 == after->q1 && before->q2 == after->q2 &&
                before->q3 == after->q3);
        assert(before->touch_level == after->touch_level);
        assert(before->raw_length == after->raw_length);
        assert(memcmp(before->raw, after->raw, FP_DIAG_RAW_BYTES) == 0);
    }
    /* A reload continues the sequence rather than restarting it. */
    assert(restored.next_sequence == log.next_sequence);
}

static void test_serialize_is_little_endian_and_self_describing(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 0x0102U);
    fp_diag_record_t record = make_record(0x0CU, 2U, SFM_RX_BAD_CHECKSUM);
    record.user_id = 0x0304U;
    fp_diag_log_record(&log, &record);

    uint8_t blob[FP_DIAG_BLOB_SIZE];
    assert(fp_diag_log_serialize(&log, blob, sizeof(blob)));
    assert(memcmp(blob, "FPD1", 4) == 0);
    assert(blob[4] == FP_DIAG_WIRE_VERSION);
    assert(blob[6] == (FP_DIAG_CAPACITY & 0xFFU));
    assert(blob[8] == 1U && blob[9] == 0U);          /* count */
    assert(blob[12] == 2U && blob[13] == 0U);        /* next_sequence */

    const uint8_t *slot = blob + FP_DIAG_HEADER_WIRE_SIZE;
    assert(slot[0] == 1U && slot[1] == 0U);          /* sequence */
    assert(slot[8] == 0x02U && slot[9] == 0x01U);    /* boot_id, LE */
    assert(slot[10] == 0x04U && slot[11] == 0x03U);  /* user_id, LE */
    assert(slot[14] == 0x0CU);                       /* command */
    assert(slot[17] == SFM_RX_BAD_CHECKSUM);
}

static void test_deserialize_rejects_bad_blobs(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 1U);
    fp_diag_record_t record = make_record(0x0CU, 1U, SFM_RX_COMPLETE);
    fp_diag_log_record(&log, &record);

    uint8_t blob[FP_DIAG_BLOB_SIZE];
    assert(fp_diag_log_serialize(&log, blob, sizeof(blob)));

    fp_diag_log_t out;
    uint8_t corrupt[FP_DIAG_BLOB_SIZE];

    memcpy(corrupt, blob, sizeof(corrupt));
    corrupt[0] = 'X';                                 /* wrong magic */
    assert(!fp_diag_log_deserialize(&out, corrupt, sizeof(corrupt)));

    memcpy(corrupt, blob, sizeof(corrupt));
    corrupt[4] = FP_DIAG_WIRE_VERSION + 1U;           /* future firmware */
    assert(!fp_diag_log_deserialize(&out, corrupt, sizeof(corrupt)));

    memcpy(corrupt, blob, sizeof(corrupt));
    corrupt[6] = (uint8_t)(FP_DIAG_CAPACITY + 1U);    /* different capacity */
    assert(!fp_diag_log_deserialize(&out, corrupt, sizeof(corrupt)));

    memcpy(corrupt, blob, sizeof(corrupt));
    corrupt[8] = (uint8_t)(FP_DIAG_CAPACITY + 1U);    /* count out of range */
    corrupt[9] = 0U;
    assert(!fp_diag_log_deserialize(&out, corrupt, sizeof(corrupt)));

    memcpy(corrupt, blob, sizeof(corrupt));
    corrupt[10] = (uint8_t)FP_DIAG_CAPACITY;          /* head out of range */
    corrupt[11] = 0U;
    assert(!fp_diag_log_deserialize(&out, corrupt, sizeof(corrupt)));

    /* A short read must be refused rather than parsed from a partial buffer. */
    assert(!fp_diag_log_deserialize(&out, blob, sizeof(blob) - 1U));
    assert(!fp_diag_log_serialize(&log, blob, sizeof(blob) - 1U));
}

static void test_raw_length_is_clamped_on_every_path(void)
{
    fp_diag_log_t log;
    fp_diag_log_init(&log, 1U);
    fp_diag_record_t record = make_record(0x0CU, 1U, SFM_RX_COMPLETE);
    record.raw_length = 200U;                         /* impossible input */
    fp_diag_log_record(&log, &record);
    assert(fp_diag_log_at(&log, 0)->raw_length == FP_DIAG_RAW_BYTES);

    uint8_t blob[FP_DIAG_BLOB_SIZE];
    assert(fp_diag_log_serialize(&log, blob, sizeof(blob)));
    blob[FP_DIAG_HEADER_WIRE_SIZE + 22U] = 250U;      /* corrupt on the wire */
    fp_diag_log_t out;
    assert(fp_diag_log_deserialize(&out, blob, sizeof(blob)));
    assert(fp_diag_log_at(&out, 0)->raw_length == FP_DIAG_RAW_BYTES);
}

static void test_format_fits_worst_case(void)
{
    fp_diag_record_t record;
    memset(&record, 0, sizeof(record));
    record.sequence = 0xFFFFFFFFU;
    record.uptime_ms = 0xFFFFFFFFU;
    record.boot_id = 0xFFFFU;
    record.user_id = 0xFFFFU;
    record.duration_ms = 0xFFFFU;
    record.command = 0xFFU;
    record.attempt = 0xFFU;
    record.scan_status = (int8_t)TZM1026_SCAN_HARDWARE_ERROR;
    record.rx_status = SFM_RX_WRONG_COMMAND;   /* longest name */
    record.q1 = record.q2 = record.q3 = 0xFFU;
    record.touch_level = 0xFFU;
    record.raw_length = FP_DIAG_RAW_BYTES;
    memset(record.raw, 0xFF, FP_DIAG_RAW_BYTES);

    char line[FP_DIAG_LINE_SIZE];
    assert(fp_diag_log_format(&record, line, sizeof(line)));
    assert(strstr(line, "rx=WRONG_ACK_COMMAND") != NULL);
    assert(strstr(line, "scan=HARDWARE_ERROR") != NULL);
    assert(strstr(line, "raw=FFFFFFFFFFFFFFFF") != NULL);
}

static void test_format_renders_the_unverified_case(void)
{
    /* The exact frame from docs/TM1026M_SERIAL_EVIDENCE.md that the driver
     * currently maps to UNVERIFIED. This is the line the field log has to
     * make greppable. */
    fp_diag_record_t record;
    memset(&record, 0, sizeof(record));
    record.sequence = 42U;
    record.boot_id = 3U;
    record.uptime_ms = 125430U;
    record.command = 0x0CU;
    record.attempt = 1U;
    record.duration_ms = 318U;
    record.rx_status = SFM_RX_COMPLETE;
    record.scan_status = (int8_t)TZM1026_SCAN_UNVERIFIED;
    record.q3 = 0x83U;
    record.touch_level = 1U;
    record.raw_length = 8U;
    const uint8_t frame[8] = {0xF5, 0x0C, 0x00, 0x00, 0x83, 0x00, 0x8F, 0xF5};
    memcpy(record.raw, frame, sizeof(frame));

    char line[FP_DIAG_LINE_SIZE];
    assert(fp_diag_log_format(&record, line, sizeof(line)));
    assert(strcmp(line,
            "FPDIAG seq=42 boot=3 t=125430 try=1 cmd=0x0C touch=1 dur=318 "
            "rx=VALID_ACK scan=UNVERIFIED Q=00/00/83 uid=0 "
            "raw=F50C000083008FF5") == 0);

    /* Truncation must be reported, never silently emitted. */
    char tiny[24];
    assert(!fp_diag_log_format(&record, tiny, sizeof(tiny)));
    assert(tiny[sizeof(tiny) - 1U] == '\0');
}

static void test_format_handles_a_transaction_with_no_bytes(void)
{
    fp_diag_record_t record;
    memset(&record, 0, sizeof(record));
    record.sequence = 1U;
    record.command = 0x0CU;
    record.rx_status = SFM_RX_NO_BYTES;
    record.scan_status = (int8_t)TZM1026_SCAN_TIMEOUT;
    record.duration_ms = 3500U;

    char line[FP_DIAG_LINE_SIZE];
    assert(fp_diag_log_format(&record, line, sizeof(line)));
    assert(strstr(line, "rx=NO_BYTES") != NULL);
    assert(strstr(line, "raw=<none>") != NULL);
}

static void test_status_names_cover_every_enumerator(void)
{
    const uint8_t rx_values[] = {SFM_RX_COMPLETE, SFM_RX_NO_BYTES,
            SFM_RX_PARTIAL, SFM_RX_BAD_START, SFM_RX_BAD_END,
            SFM_RX_BAD_RESERVED, SFM_RX_BAD_CHECKSUM, SFM_RX_WRONG_COMMAND,
            SFM_RX_UART_ERROR};
    for (size_t index = 0; index < sizeof(rx_values); index++) {
        const char *name = fp_diag_rx_status_name(rx_values[index]);
        assert(strcmp(name, "UNKNOWN_RX") != 0);
    }
    assert(strcmp(fp_diag_rx_status_name(0xEEU), "UNKNOWN_RX") == 0);

    const int8_t scan_values[] = {(int8_t)TZM1026_SCAN_NO_FINGER,
            (int8_t)TZM1026_SCAN_MATCH, (int8_t)TZM1026_SCAN_NO_MATCH,
            (int8_t)TZM1026_SCAN_TIMEOUT, (int8_t)TZM1026_SCAN_MALFORMED,
            (int8_t)TZM1026_SCAN_HARDWARE_ERROR,
            (int8_t)TZM1026_SCAN_MODULE_ERROR,
            (int8_t)TZM1026_SCAN_UNVERIFIED};
    for (size_t index = 0; index < sizeof(scan_values); index++) {
        assert(strcmp(fp_diag_scan_status_name(scan_values[index]),
                "OTHER") != 0);
    }
    assert(strcmp(fp_diag_scan_status_name(FP_DIAG_SCAN_STATUS_PENDING),
            "PENDING") == 0);
}

static void test_null_arguments_are_inert(void)
{
    fp_diag_record_t record = make_record(0x0CU, 1U, SFM_RX_COMPLETE);
    char line[FP_DIAG_LINE_SIZE];

    fp_diag_log_init(NULL, 1U);
    fp_diag_log_record(NULL, &record);
    assert(!fp_diag_log_set_last_scan_status(NULL, 0x0CU, 0));
    fp_diag_log_mark_persisted(NULL);
    assert(fp_diag_log_count(NULL) == 0);
    assert(fp_diag_log_at(NULL, 0) == NULL);
    assert(fp_diag_log_dirty(NULL) == 0);
    assert(!fp_diag_log_format(NULL, line, sizeof(line)));
    assert(line[0] == '\0');
    assert(!fp_diag_log_format(&record, NULL, 16U));
    assert(!fp_diag_log_serialize(NULL, (uint8_t *)line, sizeof(line)));

    fp_diag_log_t log;
    fp_diag_log_init(&log, 1U);
    fp_diag_log_record(&log, NULL);
    assert(fp_diag_log_count(&log) == 0);
    assert(!fp_diag_log_deserialize(&log, NULL, FP_DIAG_BLOB_SIZE));
}

int main(void)
{
    test_init_starts_empty();
    test_records_are_sequenced_and_stamped();
    test_scan_status_patches_only_the_newest();
    test_scan_status_is_dropped_when_no_frame_was_sent();
    test_ring_overwrites_oldest_and_keeps_order();
    test_dirty_tracking();
    test_serialize_roundtrip_preserves_every_field();
    test_serialize_is_little_endian_and_self_describing();
    test_deserialize_rejects_bad_blobs();
    test_raw_length_is_clamped_on_every_path();
    test_format_fits_worst_case();
    test_format_renders_the_unverified_case();
    test_format_handles_a_transaction_with_no_bytes();
    test_status_names_cover_every_enumerator();
    test_null_arguments_are_inert();
    printf("fp_diag_log tests passed\n");
    return 0;
}
