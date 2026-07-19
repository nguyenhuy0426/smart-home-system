#ifndef GP2Y_CALIBRATION_STORE_H
#define GP2Y_CALIBRATION_STORE_H

#include <stdbool.h>
#include <stdint.h>

#define GP2Y_CALIBRATION_RECORD_MAGIC UINT32_C(0x47503259)
#define GP2Y_CALIBRATION_RECORD_VERSION 1U

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    int32_t voc_millivolts;
    uint32_t checksum;
} gp2y_calibration_record_t;

typedef struct {
    bool (*read_slot)(void *context, uint8_t slot,
                      gp2y_calibration_record_t *record);
    bool (*write_slot)(void *context, uint8_t slot,
                       const gp2y_calibration_record_t *record);
    bool (*read_active_slot)(void *context, uint8_t *slot);
    bool (*write_active_slot)(void *context, uint8_t slot);
    bool (*commit)(void *context);
    void *context;
} gp2y_calibration_store_ops_t;

void gp2y_calibration_record_create(int voc_millivolts,
                                    gp2y_calibration_record_t *record);
bool gp2y_calibration_store_record_valid(
        const gp2y_calibration_record_t *record);
bool gp2y_calibration_store_load(const gp2y_calibration_store_ops_t *operations,
                                 int *voc_millivolts);
bool gp2y_calibration_store_commit(
        const gp2y_calibration_store_ops_t *operations,
        int candidate_voc_millivolts,
        int *verified_voc_millivolts);

#endif
