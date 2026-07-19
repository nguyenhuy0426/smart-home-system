#include "gp2y_calibration_store.h"

#include <stddef.h>
#include <string.h>

#define GP2Y_SHARP_CLEAN_AIR_MAX_MV 1500

static uint32_t record_checksum(const gp2y_calibration_record_t *record)
{
    uint32_t hash = UINT32_C(2166136261);
    const uint8_t *bytes = (const uint8_t *)record;
    size_t count = offsetof(gp2y_calibration_record_t, checksum);
    for (size_t i = 0; i < count; ++i) {
        hash ^= bytes[i];
        hash *= UINT32_C(16777619);
    }
    return hash;
}

void gp2y_calibration_record_create(int voc_millivolts,
                                    gp2y_calibration_record_t *record)
{
    if (record == NULL) return;
    memset(record, 0, sizeof(*record));
    record->magic = GP2Y_CALIBRATION_RECORD_MAGIC;
    record->version = GP2Y_CALIBRATION_RECORD_VERSION;
    record->voc_millivolts = voc_millivolts;
    record->checksum = record_checksum(record);
}

bool gp2y_calibration_store_record_valid(
        const gp2y_calibration_record_t *record)
{
    return record != NULL && record->magic == GP2Y_CALIBRATION_RECORD_MAGIC &&
            record->version == GP2Y_CALIBRATION_RECORD_VERSION &&
            record->voc_millivolts >= 0 &&
            record->voc_millivolts <= GP2Y_SHARP_CLEAN_AIR_MAX_MV &&
            record->checksum == record_checksum(record);
}

static bool records_equal(const gp2y_calibration_record_t *left,
                          const gp2y_calibration_record_t *right)
{
    return left != NULL && right != NULL &&
            memcmp(left, right, sizeof(*left)) == 0;
}

bool gp2y_calibration_store_load(const gp2y_calibration_store_ops_t *operations,
                                 int *voc_millivolts)
{
    if (voc_millivolts != NULL) *voc_millivolts = 0;
    if (operations == NULL || voc_millivolts == NULL ||
            operations->read_slot == NULL ||
            operations->read_active_slot == NULL) {
        return false;
    }
    uint8_t active = 0U;
    if (!operations->read_active_slot(operations->context, &active) ||
            active > 1U) {
        active = 0U;
    }
    gp2y_calibration_record_t record;
    if (operations->read_slot(operations->context, active, &record) &&
            gp2y_calibration_store_record_valid(&record)) {
        *voc_millivolts = record.voc_millivolts;
        return true;
    }
    uint8_t fallback = active == 0U ? 1U : 0U;
    if (operations->read_slot(operations->context, fallback, &record) &&
            gp2y_calibration_store_record_valid(&record)) {
        *voc_millivolts = record.voc_millivolts;
        return true;
    }
    return false;
}

bool gp2y_calibration_store_commit(
        const gp2y_calibration_store_ops_t *operations,
        int candidate_voc_millivolts,
        int *verified_voc_millivolts)
{
    if (verified_voc_millivolts != NULL) *verified_voc_millivolts = 0;
    if (operations == NULL || verified_voc_millivolts == NULL ||
            operations->read_slot == NULL || operations->write_slot == NULL ||
            operations->read_active_slot == NULL ||
            operations->write_active_slot == NULL ||
            operations->commit == NULL) {
        return false;
    }
    gp2y_calibration_record_t candidate;
    gp2y_calibration_record_create(candidate_voc_millivolts, &candidate);
    if (!gp2y_calibration_store_record_valid(&candidate)) return false;

    uint8_t previous_active = 0U;
    if (!operations->read_active_slot(operations->context, &previous_active) ||
            previous_active > 1U) {
        previous_active = 0U;
    }
    uint8_t target = previous_active == 0U ? 1U : 0U;
    if (!operations->write_slot(operations->context, target, &candidate) ||
            !operations->commit(operations->context)) {
        return false;
    }
    gp2y_calibration_record_t readback;
    if (!operations->read_slot(operations->context, target, &readback) ||
            !records_equal(&candidate, &readback) ||
            !gp2y_calibration_store_record_valid(&readback)) {
        return false;
    }
    if (!operations->write_active_slot(operations->context, target) ||
            !operations->commit(operations->context)) {
        (void)operations->write_active_slot(operations->context, previous_active);
        (void)operations->commit(operations->context);
        return false;
    }
    uint8_t active_readback = 0U;
    if (!operations->read_active_slot(operations->context, &active_readback) ||
            active_readback != target ||
            !operations->read_slot(operations->context, active_readback,
                    &readback) ||
            !records_equal(&candidate, &readback)) {
        (void)operations->write_active_slot(operations->context, previous_active);
        (void)operations->commit(operations->context);
        return false;
    }
    *verified_voc_millivolts = readback.voc_millivolts;
    return true;
}
