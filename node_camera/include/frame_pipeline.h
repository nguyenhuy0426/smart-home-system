#ifndef FRAME_PIPELINE_H
#define FRAME_PIPELINE_H

#include "camera_capture.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    FRAME_SINK_SD = 1U << 0,
    FRAME_SINK_WEB_UPLOAD = 1U << 1,
} frame_sink_t;

typedef bool (*frame_sink_handler_t)(const uint8_t *jpeg, size_t length,
        uint64_t captured_at_us, uint32_t timeout_ms, void *context);

typedef struct {
    frame_sink_t sink;
    const char *task_name;
    frame_sink_handler_t handler;
    void *context;
    uint32_t timeout_ms;
} frame_sink_config_t;

typedef struct {
    uint32_t enqueued;
    uint32_t dequeued;
    uint32_t succeeded;
    uint32_t failed;
    uint32_t queue_full_drops;
    uint32_t intake_paused_drops;
    uint32_t drained_drops;
    uint32_t current_depth;
    uint32_t high_water_depth;
    uint32_t last_latency_ms;
    uint32_t maximum_latency_ms;
    uint32_t stack_hwm_bytes;
    uint32_t forward_progress;
} frame_sink_stats_t;

typedef struct {
    uint32_t submitted;
    uint32_t copied;
    uint32_t no_sink_skips;
    uint32_t allocation_failures;
    uint32_t queue_full_drops;
    uint32_t completed;
    uint32_t sink_failures;
    uint32_t queued;
    uint32_t queue_capacity;
    uint32_t enabled_sinks;
    size_t retained_bytes;
    size_t maximum_retained_bytes;
    uint64_t copied_bytes;
    uint32_t queue_high_water;
    uint32_t invalid_frame_drops;
    uint32_t retained_limit_drops;
    uint32_t latest_updates;
    uint32_t latest_replacements;
    uint32_t latest_copy_requests;
    uint32_t latest_copy_successes;
    uint32_t latest_copy_misses;
    uint32_t latest_copy_allocation_failures;
    size_t latest_bytes;
    uint64_t latest_captured_at_us;
    frame_sink_stats_t sd;
    frame_sink_stats_t web_upload;
} frame_pipeline_stats_t;

bool frame_pipeline_register_sink(const frame_sink_config_t *config);
bool frame_pipeline_set_sink_accepting(frame_sink_t sink, bool accepting,
                                       bool drop_queued);
bool frame_pipeline_init(void);
bool frame_pipeline_submit(const camera_frame_t *frame);
bool frame_pipeline_copy_latest(uint8_t **jpeg, size_t *length,
                                uint64_t *captured_at_us);
void frame_pipeline_get_stats(frame_pipeline_stats_t *stats);

#endif
