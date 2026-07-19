#include "camera_runtime.h"

#include "ble_mesh_handler.h"
#include "camera_capture.h"
#include "camera_server.h"
#include "frame_pipeline.h"
#include "runtime_coordinator.h"
#include "storage_sd.h"
#include "wifi_manager.h"
#include "wifi_provisioning.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdint.h>
#include <string.h>

#define TAG "CAMERA_RUNTIME"

#define CAMERA_RUNTIME_TASK_STACK 4096
#define CAMERA_RUNTIME_TASK_PRIORITY 4
#define CAMERA_CAPTURE_PERIOD_MS 200U
#define CAMERA_DIAGNOSTIC_INTERVAL_US (10ULL * 1000ULL * 1000ULL)
#define CAMERA_RECOVERY_BACKOFF_MIN_MS 500U
#define CAMERA_RECOVERY_BACKOFF_MAX_MS 8000U

typedef struct {
    size_t length;
    size_t width;
    size_t height;
    int pixel_format;
    bool jpeg_valid;
    bool observed;
} frame_observation_t;

static camera_runtime_state_t s_state;
static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_runtime_task;
static bool s_first_frame_logged;

static void reset_watchdog(bool subscribed)
{
    if (!subscribed) return;
    esp_err_t error = esp_task_wdt_reset();
    runtime_coordinator_note_watchdog_reset(error == ESP_OK);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Camera runtime task-watchdog reset failed: %s (0x%x)",
                 esp_err_to_name(error), (unsigned)error);
    }
}

static void delay_with_watchdog(uint32_t delay_ms, bool subscribed)
{
    while (delay_ms > 0U) {
        uint32_t chunk_ms = delay_ms > 250U ? 250U : delay_ms;
        vTaskDelay(pdMS_TO_TICKS(chunk_ms));
        reset_watchdog(subscribed);
        delay_ms -= chunk_ms;
    }
}

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_UNKNOWN: return "unknown";
    case ESP_RST_POWERON: return "power_on";
    case ESP_RST_EXT: return "external_pin";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "other_wdt";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse";
    case ESP_RST_PWR_GLITCH: return "power_glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
    default: return "unrecognized";
    }
}

static bool capture_and_return(frame_observation_t *observation)
{
    camera_frame_t frame = {0};
    if (!camera_capture_acquire(&frame)) return false;

    frame_observation_t current = {
        .length = frame.length,
        .width = frame.width,
        .height = frame.height,
        .pixel_format = frame.pixel_format,
        .jpeg_valid = frame.jpeg_valid,
        .observed = true,
    };
    (void)frame_pipeline_submit(&frame);
    camera_capture_release(&frame);
    runtime_coordinator_note_progress();
    if (observation != NULL) *observation = current;
    return true;
}

static void log_first_frame(const frame_observation_t *frame)
{
    camera_capture_stats_t stats;
    camera_capture_get_stats(&stats);
    ESP_LOGI(TAG,
             "First real local frame: len=%u width=%u height=%u pixel_format=%s(%d) jpeg_valid=%d",
             (unsigned)frame->length, (unsigned)frame->width,
             (unsigned)frame->height,
             camera_capture_pixel_format_name(frame->pixel_format),
             frame->pixel_format, frame->jpeg_valid);
    ESP_LOGI(TAG,
             "Framebuffer ownership after first frame: acquired=%u returned=%u outstanding=%u release_errors=%u ownership_ok=%d",
             (unsigned)stats.framebuffer_acquire_count,
             (unsigned)stats.framebuffer_return_count,
             (unsigned)stats.framebuffer_outstanding_count,
             (unsigned)stats.release_error_count, stats.ownership_ok);
    s_first_frame_logged = true;
}

static void log_diagnostics(uint64_t elapsed_us, uint32_t interval_success,
                            uint32_t interval_failure,
                            const frame_observation_t *last_frame)
{
    camera_capture_stats_t stats;
    camera_capture_get_stats(&stats);
    wifi_manager_stats_t wifi_stats;
    wifi_manager_get_stats(&wifi_stats);
    camera_server_stats_t server_stats;
    camera_server_get_stats(&server_stats);
    wifi_provisioning_stats_t provisioning_stats;
    wifi_provisioning_get_stats(&provisioning_stats);
    frame_pipeline_stats_t pipeline_stats;
    frame_pipeline_get_stats(&pipeline_stats);
    runtime_coordinator_stats_t coordinator_stats;
    runtime_coordinator_get_stats(&coordinator_stats);
    storage_sd_stats_t sd_stats;
    storage_sd_get_stats(&sd_stats);
    camera_runtime_state_t runtime_state;
    portENTER_CRITICAL(&s_state_lock);
    runtime_state = s_state;
    portEXIT_CRITICAL(&s_state_lock);
    bool ble_ready;
    bool mesh_provisioned;
    ble_mesh_handler_get_state(&ble_ready, &mesh_provisioned);
    uint64_t fps_x100 = elapsed_us == 0 ? 0 :
            ((uint64_t)interval_success * 100ULL * 1000000ULL) / elapsed_us;

    ESP_LOGI(TAG,
             "Capture interval=%llums fps=%llu.%02llu ok=%u fail=%u total_ok=%u total_fail=%u last_seen=%d last_len=%u last_size=%ux%u format=%s(%d) jpeg_markers_valid=%d",
             (unsigned long long)(elapsed_us / 1000ULL),
             (unsigned long long)(fps_x100 / 100ULL),
             (unsigned long long)(fps_x100 % 100ULL),
             (unsigned)interval_success, (unsigned)interval_failure,
             (unsigned)stats.capture_success_count,
             (unsigned)stats.capture_failure_count,
             last_frame->observed,
             (unsigned)last_frame->length, (unsigned)last_frame->width,
             (unsigned)last_frame->height,
             camera_capture_pixel_format_name(last_frame->pixel_format),
             last_frame->pixel_format, last_frame->jpeg_valid);
    ESP_LOGI(TAG,
             "Runtime camera_ready=%d init=%u/%u recovery=%u fb_acquired=%u fb_returned=%u fb_outstanding=%u release_errors=%u ownership_ok=%d heap_free=%u heap_min=%u internal_free=%u internal_min=%u core=%d stack_hwm_bytes=%u ble_ready=%d mesh_provisioned=%d config_provisioned=%d nvs_ready=%d wifi_connected=%d gateway_configured=%d gateway_runtime=not_used",
             stats.ready, (unsigned)stats.init_success_count,
             (unsigned)stats.init_attempt_count,
             (unsigned)stats.recovery_attempt_count,
             (unsigned)stats.framebuffer_acquire_count,
             (unsigned)stats.framebuffer_return_count,
             (unsigned)stats.framebuffer_outstanding_count,
             (unsigned)stats.release_error_count,
             stats.ownership_ok,
             (unsigned)esp_get_free_heap_size(),
             (unsigned)esp_get_minimum_free_heap_size(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             xPortGetCoreID(), (unsigned)uxTaskGetStackHighWaterMark(NULL),
             ble_ready, mesh_provisioned,
             runtime_state.config_provisioned, runtime_state.nvs_ready,
             wifi_manager_is_connected(), runtime_state.gateway_configured);
    ESP_LOGI(TAG,
             "Network wifi_init=%d should_connect=%d ip=%s sta_start=%u disconnects=%u got_ip=%u connect_attempts=%u connect_call_fail=%u retry_wake=%u retry_attempts=%u retry_timeouts=%u retry_delay_ms=%u server_started=%d snapshot_bound=%d rtsp_bound=%d server_start=%u/%u listener_fail=%u listener_restart=%u clients=%u client_max=%u connects=%u disconnect_count=%u rejects=%u rtsp_sockets=%u socket_max=%u",
             wifi_stats.initialized, wifi_stats.should_connect,
             wifi_stats.ipv4[0] == '\0' ? "none" : wifi_stats.ipv4,
             (unsigned)wifi_stats.sta_start_event_count,
             (unsigned)wifi_stats.disconnect_event_count,
             (unsigned)wifi_stats.got_ip_event_count,
             (unsigned)wifi_stats.connect_attempt_count,
             (unsigned)wifi_stats.connect_call_failure_count,
             (unsigned)wifi_stats.retry_wakeup_count,
             (unsigned)wifi_stats.retry_attempt_count,
             (unsigned)wifi_stats.retry_timeout_count,
             (unsigned)wifi_stats.current_retry_delay_ms,
             server_stats.started, server_stats.snapshot_bound,
             server_stats.listener_bound,
             (unsigned)server_stats.start_success_count,
             (unsigned)server_stats.start_attempt_count,
             (unsigned)server_stats.listener_failure_count,
             (unsigned)server_stats.listener_restart_count,
             (unsigned)server_stats.active_client_count,
             (unsigned)server_stats.max_active_client_count,
             (unsigned)server_stats.client_connect_count,
             (unsigned)server_stats.client_disconnect_count,
             (unsigned)server_stats.client_rejection_count,
             (unsigned)server_stats.current_rtsp_socket_count,
             (unsigned)server_stats.max_rtsp_socket_count);
    ESP_LOGI(TAG,
             "Media auth_reject=%u methods=o%u/d%u/s%u/p%u/t%u snapshots=%u/%u snapshot_auth_reject=%u snapshot_fail=%u frames_captured=%u transmitted=%u dropped=%u copy_fail=%u rtp_packets=%u rtp_bytes=%llu rtp_send_fail=%u last_frame_bytes=%u last_send_ms=%u max_send_ms=%u control_send_fail=%u sockopt_fail=%u udp_pair_fail=%u http_stop_fail=%u control_errors=%u bad_requests=%u timeouts=%u wifi_closes=%u listener_stack_hwm_bytes=%u client_stack_min_bytes=%u",
             (unsigned)server_stats.auth_rejection_count,
             (unsigned)server_stats.options_count,
             (unsigned)server_stats.describe_count,
             (unsigned)server_stats.setup_count,
             (unsigned)server_stats.play_count,
             (unsigned)server_stats.teardown_count,
             (unsigned)server_stats.snapshot_success_count,
             (unsigned)server_stats.snapshot_request_count,
             (unsigned)server_stats.snapshot_auth_rejection_count,
             (unsigned)server_stats.snapshot_failure_count,
             (unsigned)server_stats.frame_capture_count,
             (unsigned)server_stats.frame_transmit_count,
             (unsigned)server_stats.frame_drop_count,
             (unsigned)server_stats.frame_copy_failure_count,
             (unsigned)server_stats.rtp_packet_count,
             (unsigned long long)server_stats.rtp_byte_count,
             (unsigned)server_stats.rtp_send_failure_count,
             (unsigned)server_stats.last_frame_bytes,
             (unsigned)server_stats.last_frame_send_ms,
             (unsigned)server_stats.max_frame_send_ms,
             (unsigned)server_stats.control_send_failure_count,
             (unsigned)server_stats.socket_option_failure_count,
             (unsigned)server_stats.udp_pair_failure_count,
             (unsigned)server_stats.http_stop_failure_count,
             (unsigned)server_stats.control_error_count,
             (unsigned)server_stats.bad_request_count,
             (unsigned)server_stats.timeout_count,
             (unsigned)server_stats.wifi_disconnect_close_count,
             (unsigned)server_stats.listener_stack_hwm_bytes,
             (unsigned)server_stats.minimum_client_stack_hwm_bytes);
    ESP_LOGI(TAG,
             "Provisioning active=%d state=%s worker=%d ap_start=%u ap_stop=%u requests=%u errors=%u interface_reject=%u csrf_reject=%u scans=%u scan_fail=%u submissions=%u rejected=%u stage_fail=%u connect_ok=%u connect_fail=%u ap_clients=%u/%u retry_exhausted=%u",
             provisioning_stats.active, provisioning_stats.state,
             provisioning_stats.worker_active,
             (unsigned)provisioning_stats.ap_start_count,
             (unsigned)provisioning_stats.ap_stop_count,
             (unsigned)provisioning_stats.request_count,
             (unsigned)provisioning_stats.request_error_count,
             (unsigned)provisioning_stats.interface_rejection_count,
             (unsigned)provisioning_stats.csrf_rejection_count,
             (unsigned)provisioning_stats.scan_request_count,
             (unsigned)provisioning_stats.scan_failure_count,
             (unsigned)provisioning_stats.credential_submission_count,
             (unsigned)provisioning_stats.credential_rejection_count,
             (unsigned)provisioning_stats.credential_stage_failure_count,
             (unsigned)provisioning_stats.candidate_connect_success_count,
             (unsigned)provisioning_stats.candidate_connect_failure_count,
             (unsigned)wifi_stats.ap_station_connect_count,
             (unsigned)wifi_stats.ap_station_disconnect_count,
             (unsigned)wifi_stats.retry_exhausted_count);
    ESP_LOGI(TAG,
             "Coordinator state=%s events=0x%03x transitions=%u invalid_transitions=%u waits=%u wait_timeouts=%u progress=%u last_progress_ms=%llu watchdog_subscriptions=%u watchdog_resets=%u watchdog_errors=%u pipeline_sinks=0x%x queue=%u/%u high=%u submitted=%u copied=%u copied_bytes=%llu latest_updates=%u latest_bytes=%u latest_copy=%u/%u latest_miss=%u latest_alloc_fail=%u no_sink=%u invalid_drop=%u queue_drop=%u retained_drop=%u alloc_fail=%u completed=%u sink_fail=%u retained=%u/%u",
             runtime_coordinator_state_name(coordinator_stats.state),
             (unsigned)coordinator_stats.events,
             (unsigned)coordinator_stats.transition_count,
             (unsigned)coordinator_stats.invalid_transition_count,
             (unsigned)coordinator_stats.wait_count,
             (unsigned)coordinator_stats.wait_timeout_count,
             (unsigned)coordinator_stats.forward_progress,
             (unsigned long long)coordinator_stats.last_progress_ms,
             (unsigned)coordinator_stats.watchdog_subscription_count,
             (unsigned)coordinator_stats.watchdog_reset_count,
             (unsigned)coordinator_stats.watchdog_error_count,
             (unsigned)pipeline_stats.enabled_sinks,
             (unsigned)pipeline_stats.queued,
             (unsigned)pipeline_stats.queue_capacity,
             (unsigned)pipeline_stats.queue_high_water,
             (unsigned)pipeline_stats.submitted,
             (unsigned)pipeline_stats.copied,
             (unsigned long long)pipeline_stats.copied_bytes,
             (unsigned)pipeline_stats.latest_updates,
             (unsigned)pipeline_stats.latest_bytes,
             (unsigned)pipeline_stats.latest_copy_successes,
             (unsigned)pipeline_stats.latest_copy_requests,
             (unsigned)pipeline_stats.latest_copy_misses,
             (unsigned)pipeline_stats.latest_copy_allocation_failures,
             (unsigned)pipeline_stats.no_sink_skips,
             (unsigned)pipeline_stats.invalid_frame_drops,
             (unsigned)pipeline_stats.queue_full_drops,
             (unsigned)pipeline_stats.retained_limit_drops,
             (unsigned)pipeline_stats.allocation_failures,
             (unsigned)pipeline_stats.completed,
             (unsigned)pipeline_stats.sink_failures,
             (unsigned)pipeline_stats.retained_bytes,
             (unsigned)pipeline_stats.maximum_retained_bytes);
    ESP_LOGI(TAG,
             "SD configured=%d ready=%d mounted=%d degraded=%d intake_paused=%d marker=%d one_bit=%d flash_conflict_avoided=%d mount=%u/%u retry=%u permanent_fail=%d last_mount=0x%x writes=%u/%u write_fail=%u stages=open%u short%u flush%u fsync%u close%u rename%u readback=%u/%u readback_fail=%u files=%u bytes=%llu retention=%llu min_free=%llu free=%llu low_space=%u cleanup_fail=%u full=%u deleted=%u/%llu retention_fail=%u retention_reject=%u enospc=%u format=%u/%u/%u remount=%u verify=%u/%u auto_format=%d format_limit=%u io_events=%u errno=%d latency_ms=%u/%u",
             sd_stats.configured, sd_stats.ready, sd_stats.mounted,
             sd_stats.degraded, sd_stats.intake_paused,
             sd_stats.ownership_marker_present,
             sd_stats.one_bit_mode, sd_stats.flash_led_conflict_avoided,
             (unsigned)sd_stats.mount_successes,
             (unsigned)sd_stats.mount_attempts,
             (unsigned)sd_stats.mount_retry_count,
             sd_stats.permanent_mount_failure,
             (unsigned)sd_stats.last_mount_error,
             (unsigned)sd_stats.write_successes,
             (unsigned)sd_stats.write_attempts,
             (unsigned)sd_stats.write_failures,
             (unsigned)sd_stats.open_failures,
             (unsigned)sd_stats.short_write_failures,
             (unsigned)sd_stats.flush_failures,
             (unsigned)sd_stats.fsync_failures,
             (unsigned)sd_stats.close_failures,
             (unsigned)sd_stats.rename_failures,
             (unsigned)sd_stats.readback_successes,
             (unsigned)sd_stats.readback_attempts,
             (unsigned)sd_stats.readback_failures,
             (unsigned)sd_stats.tracked_file_count,
             (unsigned long long)sd_stats.tracked_file_bytes,
             (unsigned long long)sd_stats.retention_limit_bytes,
             (unsigned long long)sd_stats.minimum_free_bytes,
             (unsigned long long)sd_stats.filesystem_free_bytes,
             (unsigned)sd_stats.low_space_events,
             (unsigned)sd_stats.cleanup_failures,
             (unsigned)sd_stats.full_card_events,
             (unsigned)sd_stats.retention_deletes,
             (unsigned long long)sd_stats.retention_deleted_bytes,
             (unsigned)sd_stats.retention_failures,
             (unsigned)sd_stats.retention_rejections,
             (unsigned)sd_stats.enospc_events,
             (unsigned)sd_stats.format_successes,
             (unsigned)sd_stats.format_attempts,
             (unsigned)sd_stats.format_failures,
             (unsigned)sd_stats.format_remounts,
             (unsigned)sd_stats.format_verification_successes,
             (unsigned)sd_stats.format_verification_failures,
             sd_stats.auto_format_on_full,
             (unsigned)sd_stats.format_failure_limit,
             (unsigned)sd_stats.removal_or_io_events,
             (int)sd_stats.last_errno,
             (unsigned)sd_stats.last_write_latency_ms,
             (unsigned)sd_stats.maximum_write_latency_ms);
    ESP_LOGI(TAG,
             "Storage SD queue=%u high=%u enqueue=%u dequeue=%u success=%u fail=%u queue_drop=%u paused_drop=%u drained_drop=%u progress=%u latency_ms=%u/%u stack_hwm_bytes=%u",
             (unsigned)pipeline_stats.sd.current_depth,
             (unsigned)pipeline_stats.sd.high_water_depth,
             (unsigned)pipeline_stats.sd.enqueued,
             (unsigned)pipeline_stats.sd.dequeued,
             (unsigned)pipeline_stats.sd.succeeded,
             (unsigned)pipeline_stats.sd.failed,
             (unsigned)pipeline_stats.sd.queue_full_drops,
             (unsigned)pipeline_stats.sd.intake_paused_drops,
             (unsigned)pipeline_stats.sd.drained_drops,
             (unsigned)pipeline_stats.sd.forward_progress,
             (unsigned)pipeline_stats.sd.last_latency_ms,
             (unsigned)pipeline_stats.sd.maximum_latency_ms,
             (unsigned)pipeline_stats.sd.stack_hwm_bytes);
    ESP_LOGI(TAG,
             "Storage WEB queue=%u high=%u enqueue=%u dequeue=%u success=%u fail=%u queue_drop=%u progress=%u latency_ms=%u/%u stack_hwm_bytes=%u",
             (unsigned)pipeline_stats.web_upload.current_depth,
             (unsigned)pipeline_stats.web_upload.high_water_depth,
             (unsigned)pipeline_stats.web_upload.enqueued,
             (unsigned)pipeline_stats.web_upload.dequeued,
             (unsigned)pipeline_stats.web_upload.succeeded,
             (unsigned)pipeline_stats.web_upload.failed,
             (unsigned)pipeline_stats.web_upload.queue_full_drops,
             (unsigned)pipeline_stats.web_upload.forward_progress,
             (unsigned)pipeline_stats.web_upload.last_latency_ms,
             (unsigned)pipeline_stats.web_upload.maximum_latency_ms,
             (unsigned)pipeline_stats.web_upload.stack_hwm_bytes);
}

static void camera_runtime_task(void *context)
{
    (void)context;
    esp_err_t watchdog_error = esp_task_wdt_add(NULL);
    bool watchdog_subscribed = watchdog_error == ESP_OK;
    runtime_coordinator_note_watchdog_subscription(watchdog_subscribed);
    if (!watchdog_subscribed) {
        ESP_LOGE(TAG, "Camera runtime task-watchdog subscription failed: %s (0x%x)",
                 esp_err_to_name(watchdog_error), (unsigned)watchdog_error);
    }
    uint64_t interval_started_us = (uint64_t)esp_timer_get_time();
    uint32_t interval_success = 0;
    uint32_t interval_failure = 0;
    uint32_t recovery_backoff_ms = CAMERA_RECOVERY_BACKOFF_MIN_MS;
    frame_observation_t last_frame = {.pixel_format = -1};

    for (;;) {
        reset_watchdog(watchdog_subscribed);
        if (!camera_capture_is_ready()) {
            ESP_LOGW(TAG,
                     "Camera not ready; recovery attempt follows bounded backoff=%ums",
                     (unsigned)recovery_backoff_ms);
            delay_with_watchdog(recovery_backoff_ms, watchdog_subscribed);
            bool recovered = camera_capture_reinitialize();
            ESP_LOGI(TAG, "Camera recovery result=%s",
                     recovered ? "ready" : "failed");
            if (recovered) {
                recovery_backoff_ms = CAMERA_RECOVERY_BACKOFF_MIN_MS;
            } else if (recovery_backoff_ms < CAMERA_RECOVERY_BACKOFF_MAX_MS) {
                recovery_backoff_ms *= 2U;
                if (recovery_backoff_ms > CAMERA_RECOVERY_BACKOFF_MAX_MS) {
                    recovery_backoff_ms = CAMERA_RECOVERY_BACKOFF_MAX_MS;
                }
            }
        } else {
            frame_observation_t observation;
            if (capture_and_return(&observation)) {
                last_frame = observation;
                ++interval_success;
                recovery_backoff_ms = CAMERA_RECOVERY_BACKOFF_MIN_MS;
                if (!s_first_frame_logged) log_first_frame(&observation);
                delay_with_watchdog(CAMERA_CAPTURE_PERIOD_MS,
                                    watchdog_subscribed);
            } else {
                ++interval_failure;
                if (camera_capture_is_ready()) {
                    delay_with_watchdog(recovery_backoff_ms,
                                        watchdog_subscribed);
                    if (recovery_backoff_ms < CAMERA_RECOVERY_BACKOFF_MAX_MS) {
                        recovery_backoff_ms *= 2U;
                        if (recovery_backoff_ms > CAMERA_RECOVERY_BACKOFF_MAX_MS) {
                            recovery_backoff_ms = CAMERA_RECOVERY_BACKOFF_MAX_MS;
                        }
                    }
                }
            }
        }

        uint64_t now_us = (uint64_t)esp_timer_get_time();
        uint64_t elapsed_us = now_us - interval_started_us;
        if (elapsed_us >= CAMERA_DIAGNOSTIC_INTERVAL_US) {
            log_diagnostics(elapsed_us, interval_success, interval_failure,
                            &last_frame);
            interval_started_us = now_us;
            interval_success = 0;
            interval_failure = 0;
        }
    }
}

bool camera_runtime_start(const camera_runtime_state_t *state)
{
    if (state == NULL || s_runtime_task != NULL) return false;
    s_state = *state;
    if (!runtime_coordinator_init() || !frame_pipeline_init()) {
        ESP_LOGE(TAG, "Could not initialize bounded runtime coordination");
        return false;
    }
    runtime_coordinator_set(RUNTIME_EVENT_CAMERA_READY,
                            camera_capture_is_ready());
    runtime_coordinator_set(RUNTIME_EVENT_STORAGE_READY, false);
    if (!runtime_coordinator_transition(RUNTIME_STATE_LOCAL_CAMERA)) {
        ESP_LOGE(TAG, "Could not enter bounded local-camera runtime state");
        return false;
    }

    esp_reset_reason_t reset_reason = esp_reset_reason();
    ESP_LOGI(TAG,
             "Local camera runtime start: reset_reason=%s(%d) camera_init_ready=%d network_required=0 config_provisioned=%d nvs_ready=%d gateway_configured=%d gateway_runtime=not_used ble_ready=%d",
             reset_reason_name(reset_reason), (int)reset_reason,
             camera_capture_is_ready(), s_state.config_provisioned,
             s_state.nvs_ready, s_state.gateway_configured,
             ble_mesh_handler_is_ready());

    frame_observation_t first_frame;
    if (capture_and_return(&first_frame)) {
        log_first_frame(&first_frame);
    } else {
        ESP_LOGW(TAG,
                 "Initial local frame acquisition failed; background recovery remains active");
    }

    if (xTaskCreate(camera_runtime_task, "camera_local_runtime",
            CAMERA_RUNTIME_TASK_STACK, NULL, CAMERA_RUNTIME_TASK_PRIORITY,
            &s_runtime_task) != pdPASS) {
        s_runtime_task = NULL;
        ESP_LOGE(TAG, "Could not create local camera runtime task");
        return false;
    }
    ESP_LOGI(TAG,
             "Local capture task started unpinned: priority=%u stack=%u period_ms=%u diagnostics_ms=%u",
             CAMERA_RUNTIME_TASK_PRIORITY, CAMERA_RUNTIME_TASK_STACK,
             CAMERA_CAPTURE_PERIOD_MS,
             (unsigned)(CAMERA_DIAGNOSTIC_INTERVAL_US / 1000ULL));
    return true;
}

void camera_runtime_update_config_state(bool config_provisioned,
                                        bool gateway_configured)
{
    portENTER_CRITICAL(&s_state_lock);
    s_state.config_provisioned = config_provisioned;
    s_state.gateway_configured = gateway_configured;
    portEXIT_CRITICAL(&s_state_lock);
}
