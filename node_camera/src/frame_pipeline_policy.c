#include "frame_pipeline_policy.h"

frame_admission_result_t frame_pipeline_admit(bool any_sink_enabled,
        bool jpeg_valid, size_t frame_bytes, size_t retained_bytes,
        size_t maximum_retained_bytes, uint32_t available_sink_slots,
        uint32_t required_sink_slots)
{
    if (!any_sink_enabled) return FRAME_ADMISSION_NO_SINK;
    if (!jpeg_valid || frame_bytes == 0U ||
            frame_bytes > maximum_retained_bytes) {
        return FRAME_ADMISSION_INVALID_FRAME;
    }
    if (required_sink_slots == 0U ||
            available_sink_slots < required_sink_slots) {
        return FRAME_ADMISSION_QUEUE_FULL;
    }
    if (retained_bytes > maximum_retained_bytes - frame_bytes) {
        return FRAME_ADMISSION_RETAINED_LIMIT;
    }
    return FRAME_ADMISSION_ACCEPT;
}

uint32_t frame_pipeline_backoff_ms(uint32_t failures, uint32_t minimum_ms,
                                   uint32_t maximum_ms)
{
    if (minimum_ms == 0U || maximum_ms < minimum_ms) return 0U;
    uint32_t delay = minimum_ms;
    while (failures > 0U && delay < maximum_ms) {
        delay = delay > maximum_ms / 2U ? maximum_ms : delay * 2U;
        --failures;
    }
    return delay;
}
