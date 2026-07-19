#include "adc_reader.h"
#include "adc_sample_math.h"

#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "rom/ets_sys.h"

#include <limits.h>
#include <string.h>

#define TAG "ADC_READER"
#define ADC_RAW_MAX_12BIT 4095

static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;

bool adc_manager_create(adc_manager_t *manager, adc_unit_t unit_id)
{
    if (manager == NULL) return false;
    memset(manager, 0, sizeof(*manager));
    manager->unit_id = unit_id;
    manager->mutex = xSemaphoreCreateMutex();
    if (manager->mutex == NULL) {
        ESP_LOGE(TAG, "ADC manager mutex allocation failed");
        return false;
    }

    adc_oneshot_unit_init_cfg_t configuration = {
        .unit_id = unit_id,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    esp_err_t error = adc_oneshot_new_unit(
            &configuration, &manager->unit_handle);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "ADC unit initialization failed: %s",
                esp_err_to_name(error));
        vSemaphoreDelete(manager->mutex);
        memset(manager, 0, sizeof(*manager));
        return false;
    }
    manager->ready = true;
    ESP_LOGI(TAG, "ADC unit %d has one manager and one shared mutex", unit_id);
    return true;
}

bool adc_manager_lock(adc_manager_t *manager, TickType_t timeout)
{
    if (manager == NULL || !manager->ready || manager->mutex == NULL) {
        return false;
    }
    portENTER_CRITICAL(&s_stats_lock);
    ++manager->lock_requests;
    portEXIT_CRITICAL(&s_stats_lock);
    int64_t wait_started_us = esp_timer_get_time();
    if (xSemaphoreTake(manager->mutex, timeout) != pdTRUE) {
        portENTER_CRITICAL(&s_stats_lock);
        ++manager->lock_timeouts;
        portEXIT_CRITICAL(&s_stats_lock);
        return false;
    }
    int64_t waited_us = esp_timer_get_time() - wait_started_us;
    if (waited_us < 0) waited_us = 0;
    manager->lock_started_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_stats_lock);
    ++manager->lock_acquisitions;
    manager->total_wait_us += (uint64_t)waited_us;
    if ((uint64_t)waited_us > manager->max_wait_us) {
        manager->max_wait_us = waited_us > UINT32_MAX
                ? UINT32_MAX : (uint32_t)waited_us;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    return true;
}

void adc_manager_unlock(adc_manager_t *manager)
{
    if (manager == NULL || manager->mutex == NULL ||
            xSemaphoreGetMutexHolder(manager->mutex) !=
                    xTaskGetCurrentTaskHandle()) {
        return;
    }
    int64_t held_us = esp_timer_get_time() - manager->lock_started_us;
    if (held_us < 0) held_us = 0;
    portENTER_CRITICAL(&s_stats_lock);
    if ((uint64_t)held_us > manager->max_hold_us) {
        manager->max_hold_us = held_us > UINT32_MAX
                ? UINT32_MAX : (uint32_t)held_us;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    manager->lock_started_us = 0;
    (void)xSemaphoreGive(manager->mutex);
}

void adc_manager_get_stats(const adc_manager_t *manager,
                           adc_manager_stats_t *stats_snapshot)
{
    if (stats_snapshot == NULL) return;
    memset(stats_snapshot, 0, sizeof(*stats_snapshot));
    if (manager == NULL) return;
    portENTER_CRITICAL(&s_stats_lock);
    stats_snapshot->lock_requests = manager->lock_requests;
    stats_snapshot->lock_acquisitions = manager->lock_acquisitions;
    stats_snapshot->lock_timeouts = manager->lock_timeouts;
    stats_snapshot->max_wait_us = manager->max_wait_us;
    stats_snapshot->total_wait_us = manager->total_wait_us;
    stats_snapshot->max_hold_us = manager->max_hold_us;
    portEXIT_CRITICAL(&s_stats_lock);
}

bool adc_reader_init(adc_reader_t *reader,
                     adc_manager_t *manager,
                     adc_channel_t channel)
{
    if (reader == NULL || manager == NULL || !manager->ready ||
            manager->unit_handle == NULL) {
        return false;
    }
    if (reader->ready) {
        return reader->manager == manager && reader->channel == channel &&
                reader->calibration_handle != NULL;
    }
    memset(reader, 0, sizeof(*reader));
    adc_oneshot_chan_cfg_t channel_configuration = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_12,
    };
    esp_err_t error = adc_oneshot_config_channel(
            manager->unit_handle, channel, &channel_configuration);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "ADC channel %d configuration failed: %s",
                channel, esp_err_to_name(error));
        return false;
    }

    adc_cali_curve_fitting_config_t calibration_configuration = {
        .unit_id = manager->unit_id,
        .chan = channel,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    error = adc_cali_create_scheme_curve_fitting(
            &calibration_configuration, &reader->calibration_handle);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Calibrated ADC conversion unavailable for channel %d: %s",
                channel, esp_err_to_name(error));
        return false;
    }
    reader->manager = manager;
    reader->channel = channel;
    reader->ready = true;
    return true;
}

bool adc_manager_is_owned_by_current_task(const adc_manager_t *manager)
{
    return manager != NULL && manager->mutex != NULL &&
            xSemaphoreGetMutexHolder(manager->mutex) ==
                    xTaskGetCurrentTaskHandle();
}

bool adc_reader_read_raw_locked(const adc_reader_t *reader, int *raw)
{
    if (raw != NULL) *raw = 0;
    return reader != NULL && reader->ready && reader->manager != NULL &&
            reader->manager->unit_handle != NULL && raw != NULL &&
            adc_manager_is_owned_by_current_task(reader->manager) &&
            adc_oneshot_read(reader->manager->unit_handle, reader->channel,
                    raw) == ESP_OK && *raw >= 0 && *raw <= ADC_RAW_MAX_12BIT;
}

bool adc_reader_calibrate_raw(const adc_reader_t *reader,
                              int raw,
                              int *millivolts)
{
    if (millivolts != NULL) *millivolts = 0;
    return reader != NULL && reader->ready &&
            reader->calibration_handle != NULL && raw >= 0 &&
            raw <= ADC_RAW_MAX_12BIT && millivolts != NULL &&
            adc_cali_raw_to_voltage(reader->calibration_handle, raw,
                    millivolts) == ESP_OK && *millivolts >= 0;
}

sensor_status_t adc_reader_read_locked(const adc_reader_t *reader,
                                       size_t sample_count,
                                       unsigned delay_between_samples_us,
                                       adc_sample_result_t *result)
{
    if (result != NULL) {
        memset(result, 0, sizeof(*result));
        result->status = SENSOR_STATUS_NOT_INITIALIZED;
    }
    if (reader == NULL || !reader->ready || reader->manager == NULL ||
            reader->manager->unit_handle == NULL ||
            reader->calibration_handle == NULL || result == NULL ||
            sample_count == 0 || sample_count > 64 ||
            reader->manager->mutex == NULL ||
            !adc_manager_is_owned_by_current_task(reader->manager)) {
        return SENSOR_STATUS_NOT_INITIALIZED;
    }

    int raw_samples[64];
    int raw_min = INT_MAX;
    int raw_max = INT_MIN;
    for (size_t i = 0; i < sample_count; ++i) {
        if (adc_oneshot_read(reader->manager->unit_handle, reader->channel,
                &raw_samples[i]) != ESP_OK) {
            result->status = SENSOR_STATUS_IO_ERROR;
            return result->status;
        }
        if (raw_samples[i] < raw_min) raw_min = raw_samples[i];
        if (raw_samples[i] > raw_max) raw_max = raw_samples[i];
        if (delay_between_samples_us > 0 && i + 1 < sample_count) {
            ets_delay_us(delay_between_samples_us);
        }
    }

    int average_raw = 0;
    sensor_status_t status = adc_samples_average(
            raw_samples, sample_count, &average_raw);
    result->sample_count = sample_count;
    result->raw_first = raw_samples[0];
    result->raw_min = raw_min;
    result->raw_max = raw_max;
    result->raw_average = average_raw;
    if (status != SENSOR_STATUS_VALID) {
        result->status = status;
        return result->status;
    }

    int millivolts = 0;
    if (adc_cali_raw_to_voltage(reader->calibration_handle,
            average_raw, &millivolts) != ESP_OK || millivolts < 0) {
        result->status = SENSOR_STATUS_IO_ERROR;
        return result->status;
    }
    result->calibrated_millivolts = millivolts;
    result->saturated = raw_max >= ADC_RAW_MAX_12BIT;
    result->status = result->saturated
            ? SENSOR_STATUS_SATURATED : SENSOR_STATUS_VALID;
    return result->status;
}

sensor_status_t adc_reader_read(const adc_reader_t *reader,
                                size_t sample_count,
                                unsigned delay_between_samples_us,
                                TickType_t lock_timeout,
                                adc_sample_result_t *result)
{
    if (result != NULL) {
        memset(result, 0, sizeof(*result));
        result->status = SENSOR_STATUS_NOT_INITIALIZED;
    }
    if (reader == NULL || reader->manager == NULL || result == NULL) {
        return SENSOR_STATUS_NOT_INITIALIZED;
    }
    if (!adc_manager_lock(reader->manager, lock_timeout)) {
        result->status = SENSOR_STATUS_TIMEOUT;
        return result->status;
    }
    sensor_status_t status = adc_reader_read_locked(reader, sample_count,
            delay_between_samples_us, result);
    adc_manager_unlock(reader->manager);
    return status;
}
