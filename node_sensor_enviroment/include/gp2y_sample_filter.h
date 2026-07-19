#ifndef GP2Y_SAMPLE_FILTER_H
#define GP2Y_SAMPLE_FILTER_H

#include <stdbool.h>
#include <stddef.h>

#define GP2Y_FILTER_MAX_SAMPLES 16U

typedef struct {
    size_t sample_count;
    int raw_first;
    int raw_min;
    int raw_max;
    int raw_average;
    int millivolts_average;
    bool saturated;
} gp2y_filter_result_t;

/* Bounded trimmed mean: copy at most 16 samples, sort without heap
 * allocation, and remove one low/high outlier before averaging. */
bool gp2y_filter_samples(const int *raw_samples,
                          const int *millivolt_samples,
                          size_t sample_count,
                          gp2y_filter_result_t *result);

#endif
