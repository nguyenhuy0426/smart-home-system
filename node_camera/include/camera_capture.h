#ifndef CAMERA_CAPTURE_H
#define CAMERA_CAPTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAMERA_MAX_JPEG_BYTES (512U * 1024U)

typedef struct {
    const uint8_t *data;
    size_t length;
    size_t width;
    size_t height;
    int pixel_format;
    bool jpeg_valid;
    uint64_t captured_at_us;
    void *driver_frame;
} camera_frame_t;

typedef struct {
    uint32_t init_attempt_count;
    uint32_t init_success_count;
    uint32_t init_failure_count;
    uint32_t recovery_attempt_count;
    uint32_t capture_attempt_count;
    uint32_t capture_success_count;
    uint32_t capture_failure_count;
    uint32_t framebuffer_acquire_count;
    uint32_t framebuffer_return_count;
    uint32_t framebuffer_outstanding_count;
    uint32_t release_error_count;
    uint32_t consecutive_driver_failures;
    bool ready;
    bool ownership_ok;
} camera_capture_stats_t;

bool camera_capture_init(void);
bool camera_capture_reinitialize(void);
bool camera_capture_is_ready(void);
bool camera_capture_acquire(camera_frame_t *frame);
void camera_capture_release(camera_frame_t *frame);
void camera_capture_get_stats(camera_capture_stats_t *stats);
const char *camera_capture_pixel_format_name(int pixel_format);

#endif
