#include "camera_capture.h"
#include "board_pins.h"

#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <string.h>

#define TAG "CAMERA_CAPTURE"

#define CAMERA_CAPTURE_LOCK_MS 2000
#define CAMERA_MIN_FREE_INTERNAL_BYTES (24U * 1024U)
#define CAMERA_DRIVER_FAILURE_LIMIT 5U

static SemaphoreHandle_t s_capture_mutex;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_ready;
static bool s_driver_initialized;
static camera_capture_stats_t s_stats;

static void set_camera_ready(bool ready)
{
    portENTER_CRITICAL(&s_stats_lock);
    s_ready = ready;
    portEXIT_CRITICAL(&s_stats_lock);
}

static bool get_camera_ready(void)
{
    bool ready;
    portENTER_CRITICAL(&s_stats_lock);
    ready = s_ready;
    portEXIT_CRITICAL(&s_stats_lock);
    return ready;
}

typedef struct {
    uint32_t total_failures;
    uint32_t consecutive_driver_failures;
    bool recovery_required;
} failure_state_t;

static failure_state_t report_failure(const char *reason, bool driver_failure)
{
    failure_state_t state;
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.capture_failure_count;
    if (driver_failure &&
            s_stats.consecutive_driver_failures < CAMERA_DRIVER_FAILURE_LIMIT) {
        ++s_stats.consecutive_driver_failures;
    }
    if (driver_failure &&
            s_stats.consecutive_driver_failures >= CAMERA_DRIVER_FAILURE_LIMIT) {
        s_ready = false;
    }
    state.total_failures = s_stats.capture_failure_count;
    state.consecutive_driver_failures = s_stats.consecutive_driver_failures;
    state.recovery_required = !s_ready;
    portEXIT_CRITICAL(&s_stats_lock);

    if (state.total_failures == 1 ||
            (driver_failure && (state.consecutive_driver_failures == 1 ||
             state.consecutive_driver_failures == CAMERA_DRIVER_FAILURE_LIMIT)) ||
            (state.total_failures % 50U) == 0U) {
        ESP_LOGE(TAG,
                 "Capture failure total=%u consecutive_driver=%u: %s",
                 (unsigned)state.total_failures,
                 (unsigned)state.consecutive_driver_failures, reason);
    }
    if (driver_failure && state.recovery_required) {
        ESP_LOGE(TAG,
                 "Camera paused after %u consecutive driver failures; bounded runtime recovery required",
                 CAMERA_DRIVER_FAILURE_LIMIT);
    }
    return state;
}

static void record_init_result(bool success)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.init_attempt_count;
    if (success) {
        ++s_stats.init_success_count;
    } else {
        ++s_stats.init_failure_count;
    }
    portEXIT_CRITICAL(&s_stats_lock);
}

static void record_recovery_attempt(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.recovery_attempt_count;
    portEXIT_CRITICAL(&s_stats_lock);
}

static bool initialize_driver_locked(void)
{
    set_camera_ready(false);
    bool has_psram = esp_psram_is_initialized();
    camera_config_t config = {
        .pin_pwdn = BOARD_CAMERA_PIN_PWDN,
        .pin_reset = BOARD_CAMERA_PIN_RESET,
        .pin_xclk = BOARD_CAMERA_PIN_XCLK,
        .pin_sccb_sda = BOARD_CAMERA_PIN_SIOD,
        .pin_sccb_scl = BOARD_CAMERA_PIN_SIOC,
        .pin_d7 = BOARD_CAMERA_PIN_D7,
        .pin_d6 = BOARD_CAMERA_PIN_D6,
        .pin_d5 = BOARD_CAMERA_PIN_D5,
        .pin_d4 = BOARD_CAMERA_PIN_D4,
        .pin_d3 = BOARD_CAMERA_PIN_D3,
        .pin_d2 = BOARD_CAMERA_PIN_D2,
        .pin_d1 = BOARD_CAMERA_PIN_D1,
        .pin_d0 = BOARD_CAMERA_PIN_D0,
        .pin_vsync = BOARD_CAMERA_PIN_VSYNC,
        .pin_href = BOARD_CAMERA_PIN_HREF,
        .pin_pclk = BOARD_CAMERA_PIN_PCLK,
        .xclk_freq_hz = 20000000,
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_JPEG,
        .frame_size = has_psram ? FRAMESIZE_VGA : FRAMESIZE_QVGA,
        .jpeg_quality = has_psram ? 12 : 16,
        .fb_count = has_psram ? 2 : 1,
        .fb_location = has_psram ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM,
        .grab_mode = has_psram ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY,
        .sccb_i2c_port = -1,
    };

    if (!has_psram) {
        ESP_LOGW(TAG, "PSRAM unavailable; using one QVGA DRAM framebuffer");
    }
    esp_err_t error = esp_camera_init(&config);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "esp_camera_init failed: %s (0x%x)",
                 esp_err_to_name(error), (unsigned)error);
        record_init_result(false);
        return false;
    }
    s_driver_initialized = true;
    sensor_t *sensor = esp_camera_sensor_get();
    if (sensor == NULL) {
        ESP_LOGE(TAG, "Camera sensor was not exposed after initialization");
        (void)esp_camera_deinit();
        s_driver_initialized = false;
        record_init_result(false);
        return false;
    }
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.consecutive_driver_failures = 0;
    s_ready = true;
    portEXIT_CRITICAL(&s_stats_lock);
    record_init_result(true);
    ESP_LOGI(TAG, "Camera initialized: AI-Thinker pins, %s, JPEG quality %d, %u framebuffer(s)",
             has_psram ? "VGA/PSRAM" : "QVGA/DRAM", config.jpeg_quality,
             (unsigned)config.fb_count);
    return true;
}

static bool ensure_capture_mutex(void)
{
    if (s_capture_mutex != NULL) return true;
    s_capture_mutex = xSemaphoreCreateMutex();
    if (s_capture_mutex == NULL) {
        ESP_LOGE(TAG, "Could not allocate capture mutex");
        return false;
    }
    return true;
}

bool camera_capture_init(void)
{
    if (!ensure_capture_mutex()) return false;
    if (xSemaphoreTake(s_capture_mutex,
            pdMS_TO_TICKS(CAMERA_CAPTURE_LOCK_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Camera initialization lock timeout");
        return false;
    }
    if (s_driver_initialized) {
        bool ready = get_camera_ready();
        xSemaphoreGive(s_capture_mutex);
        return ready;
    }
    bool result = initialize_driver_locked();
    xSemaphoreGive(s_capture_mutex);
    return result;
}

bool camera_capture_reinitialize(void)
{
    if (!ensure_capture_mutex()) return false;
    if (xSemaphoreTake(s_capture_mutex,
            pdMS_TO_TICKS(CAMERA_CAPTURE_LOCK_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Camera recovery lock timeout; framebuffer may still be owned");
        return false;
    }

    set_camera_ready(false);
    record_recovery_attempt();
    if (s_driver_initialized) {
        esp_err_t error = esp_camera_deinit();
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "esp_camera_deinit failed during recovery: %s (0x%x)",
                     esp_err_to_name(error), (unsigned)error);
            xSemaphoreGive(s_capture_mutex);
            return false;
        }
        s_driver_initialized = false;
    }

    bool result = initialize_driver_locked();
    xSemaphoreGive(s_capture_mutex);
    return result;
}

bool camera_capture_is_ready(void)
{
    return get_camera_ready();
}

bool camera_capture_acquire(camera_frame_t *frame)
{
    if (frame == NULL) return false;
    memset(frame, 0, sizeof(*frame));
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.capture_attempt_count;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!camera_capture_is_ready() || s_capture_mutex == NULL) {
        report_failure("camera is not initialized", false);
        return false;
    }
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) <
            CAMERA_MIN_FREE_INTERNAL_BYTES) {
        report_failure("low internal memory", false);
        return false;
    }
    if (xSemaphoreTake(s_capture_mutex,
            pdMS_TO_TICKS(CAMERA_CAPTURE_LOCK_MS)) != pdTRUE) {
        report_failure("capture lock timeout", false);
        return false;
    }

    camera_fb_t *driver_frame = esp_camera_fb_get();
    if (driver_frame == NULL) {
        report_failure("esp_camera_fb_get returned null", true);
        xSemaphoreGive(s_capture_mutex);
        return false;
    }
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.framebuffer_acquire_count;
    portEXIT_CRITICAL(&s_stats_lock);

    bool valid_length = driver_frame->buf != NULL && driver_frame->len >= 4 &&
            driver_frame->len <= CAMERA_MAX_JPEG_BYTES;
    bool has_soi = valid_length && driver_frame->buf[0] == 0xff &&
            driver_frame->buf[1] == 0xd8;
    bool has_eoi = valid_length &&
            driver_frame->buf[driver_frame->len - 2] == 0xff &&
            driver_frame->buf[driver_frame->len - 1] == 0xd9;
    bool jpeg_valid = driver_frame->format == PIXFORMAT_JPEG && valid_length &&
            driver_frame->width > 0 && driver_frame->height > 0 &&
            has_soi && has_eoi;
    if (!jpeg_valid) {
        int pixel_format = (int)driver_frame->format;
        size_t frame_length = driver_frame->len;
        size_t frame_width = driver_frame->width;
        size_t frame_height = driver_frame->height;
        esp_camera_fb_return(driver_frame);
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.framebuffer_return_count;
        portEXIT_CRITICAL(&s_stats_lock);
        failure_state_t failure = report_failure(
                "invalid or oversized JPEG framebuffer", true);
        if (failure.consecutive_driver_failures == 1 ||
                failure.consecutive_driver_failures == CAMERA_DRIVER_FAILURE_LIMIT) {
            ESP_LOGE(TAG,
                     "Rejected framebuffer len=%u width=%u height=%u pixel_format=%s(%d) soi=%d eoi=%d",
                     (unsigned)frame_length, (unsigned)frame_width,
                     (unsigned)frame_height,
                     camera_capture_pixel_format_name(pixel_format), pixel_format,
                     has_soi, has_eoi);
        }
        xSemaphoreGive(s_capture_mutex);
        return false;
    }

    frame->data = driver_frame->buf;
    frame->length = driver_frame->len;
    frame->width = driver_frame->width;
    frame->height = driver_frame->height;
    frame->pixel_format = (int)driver_frame->format;
    frame->jpeg_valid = jpeg_valid;
    frame->captured_at_us = (uint64_t)esp_timer_get_time();
    frame->driver_frame = driver_frame;
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.capture_success_count;
    s_stats.consecutive_driver_failures = 0;
    portEXIT_CRITICAL(&s_stats_lock);
    return true;
}

void camera_capture_release(camera_frame_t *frame)
{
    if (frame == NULL || frame->driver_frame == NULL) {
        uint32_t release_errors;
        portENTER_CRITICAL(&s_stats_lock);
        release_errors = ++s_stats.release_error_count;
        portEXIT_CRITICAL(&s_stats_lock);
        if (release_errors == 1 || (release_errors % 10U) == 0U) {
            ESP_LOGE(TAG, "Ignored framebuffer release without ownership; count=%u",
                     (unsigned)release_errors);
        }
        return;
    }
    esp_camera_fb_return((camera_fb_t *)frame->driver_frame);
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.framebuffer_return_count;
    portEXIT_CRITICAL(&s_stats_lock);
    memset(frame, 0, sizeof(*frame));
    xSemaphoreGive(s_capture_mutex);
}

void camera_capture_get_stats(camera_capture_stats_t *stats)
{
    if (stats == NULL) return;
    portENTER_CRITICAL(&s_stats_lock);
    *stats = s_stats;
    stats->ready = s_ready;
    bool count_order_valid = stats->framebuffer_acquire_count >=
            stats->framebuffer_return_count;
    stats->framebuffer_outstanding_count = count_order_valid ?
            stats->framebuffer_acquire_count - stats->framebuffer_return_count : 0;
    stats->ownership_ok = count_order_valid &&
            stats->framebuffer_outstanding_count <= 1U &&
            stats->release_error_count == 0U;
    portEXIT_CRITICAL(&s_stats_lock);
}

const char *camera_capture_pixel_format_name(int pixel_format)
{
    switch ((pixformat_t)pixel_format) {
    case PIXFORMAT_RGB565: return "RGB565";
    case PIXFORMAT_YUV422: return "YUV422";
    case PIXFORMAT_YUV420: return "YUV420";
    case PIXFORMAT_GRAYSCALE: return "GRAYSCALE";
    case PIXFORMAT_JPEG: return "JPEG";
    case PIXFORMAT_RGB888: return "RGB888";
    case PIXFORMAT_RAW: return "RAW";
    case PIXFORMAT_RGB444: return "RGB444";
    case PIXFORMAT_RGB555: return "RGB555";
    case PIXFORMAT_RAW8: return "RAW8";
    default: return "UNKNOWN";
    }
}
