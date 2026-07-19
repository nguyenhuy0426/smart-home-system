#include "gp2y_sample_filter.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>

#define ADC_RAW_MAX_12BIT 4095

static void insertion_sort(int *values, size_t count)
{
    for (size_t i = 1; i < count; ++i) {
        int value = values[i];
        size_t position = i;
        while (position > 0 && values[position - 1] > value) {
            values[position] = values[position - 1];
            --position;
        }
        values[position] = value;
    }
}

bool gp2y_filter_samples(const int *raw_samples,
                          const int *millivolt_samples,
                          size_t sample_count,
                          gp2y_filter_result_t *result)
{
    if (result != NULL) memset(result, 0, sizeof(*result));
    if (raw_samples == NULL || millivolt_samples == NULL || result == NULL ||
            sample_count < 3 || sample_count > GP2Y_FILTER_MAX_SAMPLES) {
        return false;
    }

    int sorted_raw[GP2Y_FILTER_MAX_SAMPLES];
    int sorted_mv[GP2Y_FILTER_MAX_SAMPLES];
    int raw_min = INT_MAX;
    int raw_max = INT_MIN;
    for (size_t i = 0; i < sample_count; ++i) {
        if (raw_samples[i] < 0 || raw_samples[i] > ADC_RAW_MAX_12BIT ||
                millivolt_samples[i] < 0) {
            return false;
        }
        sorted_raw[i] = raw_samples[i];
        sorted_mv[i] = millivolt_samples[i];
        if (raw_samples[i] < raw_min) raw_min = raw_samples[i];
        if (raw_samples[i] > raw_max) raw_max = raw_samples[i];
    }
    insertion_sort(sorted_raw, sample_count);
    insertion_sort(sorted_mv, sample_count);

    int64_t raw_sum = 0;
    int64_t mv_sum = 0;
    for (size_t i = 1; i + 1 < sample_count; ++i) {
        raw_sum += sorted_raw[i];
        mv_sum += sorted_mv[i];
    }
    size_t retained = sample_count - 2U;
    result->sample_count = sample_count;
    result->raw_first = raw_samples[0];
    result->raw_min = raw_min;
    result->raw_max = raw_max;
    result->raw_average = (int)((raw_sum + (int64_t)retained / 2) /
            (int64_t)retained);
    result->millivolts_average = (int)((mv_sum + (int64_t)retained / 2) /
            (int64_t)retained);
    result->saturated = raw_max >= ADC_RAW_MAX_12BIT;
    return true;
}
