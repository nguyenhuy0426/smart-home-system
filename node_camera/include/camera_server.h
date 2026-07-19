#ifndef CAMERA_SERVER_H
#define CAMERA_SERVER_H

#include "nvs_config.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t start_attempt_count;
    uint32_t start_success_count;
    uint32_t listener_restart_count;
    uint32_t listener_failure_count;
    uint32_t client_connect_count;
    uint32_t client_disconnect_count;
    uint32_t client_rejection_count;
    uint32_t active_client_count;
    uint32_t max_active_client_count;
    uint32_t teardown_count;
    uint32_t timeout_count;
    uint32_t wifi_disconnect_close_count;
    uint32_t control_error_count;
    uint32_t control_send_failure_count;
    uint32_t socket_option_failure_count;
    uint32_t udp_pair_failure_count;
    uint32_t http_stop_failure_count;
    uint32_t auth_rejection_count;
    uint32_t bad_request_count;
    uint32_t options_count;
    uint32_t describe_count;
    uint32_t setup_count;
    uint32_t play_count;
    uint32_t snapshot_request_count;
    uint32_t snapshot_success_count;
    uint32_t snapshot_auth_rejection_count;
    uint32_t snapshot_failure_count;
    uint32_t storage_request_count;
    uint32_t storage_success_count;
    uint32_t storage_auth_rejection_count;
    uint32_t storage_failure_count;
    uint32_t frame_capture_count;
    uint32_t frame_transmit_count;
    uint32_t frame_drop_count;
    uint32_t frame_copy_failure_count;
    uint32_t rtp_packet_count;
    uint32_t rtp_send_failure_count;
    uint64_t rtp_byte_count;
    uint32_t current_rtsp_socket_count;
    uint32_t max_rtsp_socket_count;
    uint32_t last_frame_bytes;
    uint32_t last_frame_send_ms;
    uint32_t max_frame_send_ms;
    uint32_t listener_stack_hwm_bytes;
    uint32_t minimum_client_stack_hwm_bytes;
    bool started;
    bool snapshot_bound;
    bool listener_bound;
} camera_server_stats_t;

bool camera_server_start(const app_config_t *config);
bool camera_server_is_started(void);
void camera_server_get_stats(camera_server_stats_t *stats);

#endif
