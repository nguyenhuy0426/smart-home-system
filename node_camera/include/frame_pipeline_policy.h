#ifndef FRAME_PIPELINE_POLICY_H
#define FRAME_PIPELINE_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    FRAME_ADMISSION_ACCEPT = 0,
    FRAME_ADMISSION_NO_SINK,
    FRAME_ADMISSION_INVALID_FRAME,
    FRAME_ADMISSION_QUEUE_FULL,
    FRAME_ADMISSION_RETAINED_LIMIT,
} frame_admission_result_t;

frame_admission_result_t frame_pipeline_admit(bool any_sink_enabled,
        bool jpeg_valid, size_t frame_bytes, size_t retained_bytes,
        size_t maximum_retained_bytes, uint32_t available_sink_slots,
        uint32_t required_sink_slots);
uint32_t frame_pipeline_backoff_ms(uint32_t failures, uint32_t minimum_ms,
                                   uint32_t maximum_ms);

#endif
