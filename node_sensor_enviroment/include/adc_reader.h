#ifndef ADC_READER_H
#define ADC_READER_H

#include "sensor_status.h"

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_oneshot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    adc_oneshot_unit_handle_t unit_handle;
    SemaphoreHandle_t mutex;
    adc_unit_t unit_id;
    int64_t lock_started_us;
    uint32_t lock_requests;
    uint32_t lock_acquisitions;
    uint32_t lock_timeouts;
    uint32_t max_wait_us;
    uint64_t total_wait_us;
    uint32_t max_hold_us;
    bool ready;
} adc_manager_t;

typedef struct {
    uint32_t lock_requests;
    uint32_t lock_acquisitions;
    uint32_t lock_timeouts;
    uint32_t max_wait_us;
    uint64_t total_wait_us;
    uint32_t max_hold_us;
} adc_manager_stats_t;

typedef struct {
    sensor_status_t status;
    size_t sample_count;
    int raw_first;
    int raw_min;
    int raw_max;
    int raw_average;
    int calibrated_millivolts;
    bool saturated;
} adc_sample_result_t;

typedef struct {
    adc_manager_t *manager;
    adc_cali_handle_t calibration_handle;
    adc_channel_t channel;
    bool ready;
} adc_reader_t;

bool adc_manager_create(adc_manager_t *manager, adc_unit_t unit_id);
bool adc_manager_lock(adc_manager_t *manager, TickType_t timeout);
void adc_manager_unlock(adc_manager_t *manager);
void adc_manager_get_stats(const adc_manager_t *manager,
                           adc_manager_stats_t *stats_snapshot);
bool adc_reader_init(adc_reader_t *reader,
                     adc_manager_t *manager,
                     adc_channel_t channel);
bool adc_manager_is_owned_by_current_task(const adc_manager_t *manager);
bool adc_reader_read_raw_locked(const adc_reader_t *reader, int *raw);
bool adc_reader_calibrate_raw(const adc_reader_t *reader,
                              int raw,
                              int *millivolts);
sensor_status_t adc_reader_read_locked(const adc_reader_t *reader,
                                       size_t sample_count,
                                       unsigned delay_between_samples_us,
                                       adc_sample_result_t *result);
sensor_status_t adc_reader_read(const adc_reader_t *reader,
                                size_t sample_count,
                                unsigned delay_between_samples_us,
                                TickType_t lock_timeout,
                                adc_sample_result_t *result);

#endif
