#include "camera_server.h"

#include "camera_capture.h"
#include "camera_protocol.h"
#include "frame_pipeline.h"
#include "resource_monitor.h"
#include "nvs_config.h"
#include "storage_sd.h"
#include "wifi_manager.h"
#include "wifi_provisioning.h"

#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG "CAMERA_SERVER"
#define RTSP_MAX_CLIENTS 2
#define RTSP_SESSION_TIMEOUT_MS 30000ULL
#define RTSP_FRAME_INTERVAL_MS 100ULL
#define RTSP_RECEIVE_TIMEOUT_MS 40
#define RTSP_CONTROL_SEND_TIMEOUT_MS 1000
#define RTSP_TASK_STACK_BYTES 10240
#define RTP_PACKET_BYTES 1400
#define UDP_PORT_FIRST 6970
#define UDP_PORT_LAST 7070
#define LISTENER_RETRY_MIN_MS 500U
#define LISTENER_RETRY_MAX_MS 8000U

typedef enum {
    SESSION_CONNECTED,
    SESSION_SETUP,
    SESSION_PLAYING,
} session_state_t;

typedef struct {
    int control_socket;
    int rtp_socket;
    int rtcp_socket;
    struct sockaddr_in peer;
    struct sockaddr_in rtp_destination;
    char session_id[RTSP_SESSION_ID_MAX_BYTES];
    char request_buffer[RTSP_REQUEST_MAX_BYTES];
    size_t request_used;
    app_config_t config;
    session_state_t state;
    uint64_t last_activity_ms;
    uint64_t next_frame_ms;
    int last_control_errno;
    bool peer_closed;
    bool authenticated;
    rtp_jpeg_state_t rtp;
} rtsp_session_t;

typedef struct {
    int socket;
    struct sockaddr_in destination;
    uint32_t packet_count;
    uint64_t byte_count;
    int last_errno;
} udp_sender_context_t;

static app_config_t s_config;
static httpd_handle_t s_http_server;
static TaskHandle_t s_ble_reboot_task;
static SemaphoreHandle_t s_client_count_lock;
static unsigned s_client_count;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static camera_server_stats_t s_stats = {
    .minimum_client_stack_hwm_bytes = UINT32_MAX,
};

static void record_socket_open(unsigned count)
{
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.current_rtsp_socket_count += count;
    if (s_stats.current_rtsp_socket_count > s_stats.max_rtsp_socket_count) {
        s_stats.max_rtsp_socket_count = s_stats.current_rtsp_socket_count;
    }
    portEXIT_CRITICAL(&s_stats_lock);
}

static void record_socket_close(unsigned count)
{
    portENTER_CRITICAL(&s_stats_lock);
    if (s_stats.current_rtsp_socket_count >= count) {
        s_stats.current_rtsp_socket_count -= count;
    } else {
        s_stats.current_rtsp_socket_count = 0;
    }
    portEXIT_CRITICAL(&s_stats_lock);
}

static void close_tracked_socket(int *socket_fd)
{
    if (socket_fd == NULL || *socket_fd < 0) return;
    close(*socket_fd);
    *socket_fd = -1;
    record_socket_close(1);
}

static uint64_t monotonic_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000ULL;
}

static bool send_all(int socket_fd, const char *data, size_t length)
{
    size_t sent = 0;
    while (sent < length) {
        int result = send(socket_fd, data + sent, length - sent, 0);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) {
            portENTER_CRITICAL(&s_stats_lock);
            ++s_stats.control_send_failure_count;
            portEXIT_CRITICAL(&s_stats_lock);
            return false;
        }
        sent += (size_t)result;
    }
    return true;
}

static bool send_response(int socket_fd, uint32_t cseq, int status,
                          const char *reason, const char *extra_headers,
                          const char *body)
{
    char response[1536];
    size_t body_length = body == NULL ? 0 : strlen(body);
    int length = snprintf(response, sizeof(response),
            "RTSP/1.0 %d %s\r\nCSeq: %u\r\n%s%s%s%zu\r\n\r\n%s",
            status, reason, cseq,
            extra_headers == NULL ? "" : extra_headers,
            body == NULL ? "" : "Content-Length: ",
            body == NULL ? "" : "",
            body_length,
            body == NULL ? "" : body);
    if (body == NULL) {
        length = snprintf(response, sizeof(response),
                "RTSP/1.0 %d %s\r\nCSeq: %u\r\n%s\r\n",
                status, reason, cseq,
                extra_headers == NULL ? "" : extra_headers);
    }
    return length > 0 && (size_t)length < sizeof(response) &&
            send_all(socket_fd, response, (size_t)length);
}

static bool request_is_authorized(const rtsp_request_t *request,
                                  const app_config_t *config)
{
    static const char prefix[] = "Bearer ";
    return request->has_authorization &&
            strncmp(request->authorization, prefix, sizeof(prefix) - 1) == 0 &&
            constant_time_secret_matches(config->auth_key,
                    request->authorization + sizeof(prefix) - 1,
                    sizeof(config->auth_key));
}

static bool http_request_is_authorized(httpd_req_t *request)
{
    size_t length = httpd_req_get_hdr_value_len(request, "X-SmartHome-Auth");
    if (length == 0 || length >= sizeof(s_config.auth_key)) return false;
    char provided[sizeof(s_config.auth_key)];
    if (httpd_req_get_hdr_value_str(request, "X-SmartHome-Auth", provided,
            sizeof(provided)) != ESP_OK) return false;
    return constant_time_secret_matches(s_config.auth_key, provided,
                                        sizeof(s_config.auth_key));
}

static esp_err_t send_service_unavailable(httpd_req_t *request,
                                          const char *message)
{
    httpd_resp_set_status(request, "503 Service Unavailable");
    httpd_resp_set_type(request, "text/plain");
    httpd_resp_set_hdr(request, "Retry-After", "1");
    return httpd_resp_sendstr(request, message);
}

static uint8_t *copy_camera_frame(size_t *length)
{
    if (length == NULL) return NULL;
    *length = 0;
    uint8_t *copy = NULL;
    uint64_t captured_at_us = 0U;
    if (!frame_pipeline_copy_latest(&copy, length, &captured_at_us)) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.frame_drop_count;
        ++s_stats.frame_copy_failure_count;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGE(TAG, "No bounded latest JPEG copy is available for a network consumer");
        return NULL;
    }
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.frame_capture_count;
    portEXIT_CRITICAL(&s_stats_lock);
    (void)captured_at_us;
    return copy;
}

static esp_err_t snapshot_get_handler(httpd_req_t *request)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.snapshot_request_count;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!http_request_is_authorized(request)) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.snapshot_auth_rejection_count;
        portEXIT_CRITICAL(&s_stats_lock);
        httpd_resp_set_hdr(request, "WWW-Authenticate", "SmartHomeKey");
        return httpd_resp_send_err(request, HTTPD_401_UNAUTHORIZED,
                                   "Authentication required");
    }
    if (!wifi_manager_is_connected() || !camera_capture_is_ready()) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.snapshot_failure_count;
        portEXIT_CRITICAL(&s_stats_lock);
        return send_service_unavailable(request, "Camera unavailable");
    }
    size_t jpeg_length = 0;
    uint8_t *jpeg = copy_camera_frame(&jpeg_length);
    if (jpeg == NULL) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.snapshot_failure_count;
        portEXIT_CRITICAL(&s_stats_lock);
        return send_service_unavailable(request, "Frame capture failed");
    }
    httpd_resp_set_type(request, "image/jpeg");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-SmartHome-Node-Id", s_config.node_id);
    httpd_resp_set_hdr(request, "X-SmartHome-Room-Id", s_config.room_id);
    esp_err_t result = httpd_resp_send(request, (const char *)jpeg,
                                       jpeg_length);
    free(jpeg);
    portENTER_CRITICAL(&s_stats_lock);
    if (result == ESP_OK) ++s_stats.snapshot_success_count;
    else ++s_stats.snapshot_failure_count;
    portEXIT_CRITICAL(&s_stats_lock);
    return result;
}

static esp_err_t storage_get_handler(httpd_req_t *request)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.storage_request_count;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!http_request_is_authorized(request)) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.storage_auth_rejection_count;
        portEXIT_CRITICAL(&s_stats_lock);
        httpd_resp_set_hdr(request, "WWW-Authenticate", "SmartHomeKey");
        return httpd_resp_send_err(request, HTTPD_401_UNAUTHORIZED,
                                   "Authentication required");
    }
    size_t jpeg_length = 0U;
    uint8_t *jpeg = NULL;
    if (!storage_sd_copy_latest(&jpeg, &jpeg_length)) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.storage_failure_count;
        portEXIT_CRITICAL(&s_stats_lock);
        return send_service_unavailable(request,
                                        "No verified stored JPEG is available");
    }
    httpd_resp_set_type(request, "image/jpeg");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-SmartHome-Storage-Readback", "verified");
    esp_err_t result = httpd_resp_send(request, (const char *)jpeg,
                                       jpeg_length);
    free(jpeg);
    portENTER_CRITICAL(&s_stats_lock);
    if (result == ESP_OK) ++s_stats.storage_success_count;
    else ++s_stats.storage_failure_count;
    portEXIT_CRITICAL(&s_stats_lock);
    return result;
}

static esp_err_t provisioning_start_handler(httpd_req_t *request)
{
    if (!http_request_is_authorized(request)) {
        httpd_resp_set_hdr(request, "WWW-Authenticate", "SmartHomeKey");
        return httpd_resp_send_err(request, HTTPD_401_UNAUTHORIZED,
                                   "Authentication required");
    }
    if (request->content_len != 0) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Request body must be empty");
    }
    if (!wifi_provisioning_activate(
            WIFI_PROVISIONING_REASON_AUTHENTICATED_REQUEST)) {
        return send_service_unavailable(request,
                "Secure provisioning portal could not start");
    }
    char ssid[WIFI_SSID_MAX_BYTES + 1U];
    char ipv4[16];
    uint16_t port;
    if (!wifi_provisioning_get_ap_info(ssid, sizeof(ssid), ipv4,
                                      sizeof(ipv4), &port)) {
        return send_service_unavailable(request,
                                         "Provisioning portal is not ready");
    }
    char response[192];
    int length = snprintf(response, sizeof(response),
            "{\"started\":true,\"ssid\":\"%s\",\"url\":\"http://%s:%u/provision\",\"password_in_response\":false}",
            ssid, ipv4, (unsigned)port);
    if (length <= 0 || (size_t)length >= sizeof(response)) return ESP_FAIL;
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request, response, (size_t)length);
}

static void ble_reboot_task(void *context)
{
    (void)context;
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000)) == 0U) {
        s_ble_reboot_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(750));
    esp_restart();
}

static esp_err_t ble_reboot_handler(httpd_req_t *request)
{
    if (!http_request_is_authorized(request)) {
        httpd_resp_set_hdr(request, "WWW-Authenticate", "SmartHomeKey");
        return httpd_resp_send_err(request, HTTPD_401_UNAUTHORIZED,
                                   "Authentication required");
    }
    if (request->content_len != 0) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Request body must be empty");
    }
    if (s_ble_reboot_task == NULL && xTaskCreate(ble_reboot_task,
            "ble_reboot", 3072, NULL, 5, &s_ble_reboot_task) != pdPASS) {
        s_ble_reboot_task = NULL;
        return send_service_unavailable(request,
                                         "BLE reboot worker unavailable");
    }
    if (!nvs_config_request_ble_boot()) {
        return send_service_unavailable(request,
                                         "BLE boot request could not be stored");
    }
    xTaskNotifyGive(s_ble_reboot_task);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request,
            "{\"accepted\":true,\"mode\":\"one_shot_ble_reconfiguration\",\"secrets_in_response\":false}");
}

static const httpd_uri_t s_snapshot_uri = {
    .uri = "/api/snapshot",
    .method = HTTP_GET,
    .handler = snapshot_get_handler,
    .user_ctx = NULL,
};

static const httpd_uri_t s_storage_uri = {
    .uri = "/api/storage/latest",
    .method = HTTP_GET,
    .handler = storage_get_handler,
    .user_ctx = NULL,
};

static const httpd_uri_t s_provisioning_start_uri = {
    .uri = "/api/provisioning/start",
    .method = HTTP_POST,
    .handler = provisioning_start_handler,
    .user_ctx = NULL,
};

static const httpd_uri_t s_ble_reboot_uri = {
    .uri = "/api/provisioning/ble-reboot",
    .method = HTTP_POST,
    .handler = ble_reboot_handler,
    .user_ctx = NULL,
};

static bool stop_snapshot_server(void)
{
    if (s_http_server == NULL) return true;
    httpd_handle_t server = s_http_server;
    esp_err_t error = httpd_stop(server);
    if (error != ESP_OK) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.http_stop_failure_count;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGE(TAG, "Snapshot HTTP server stop failed: %s",
                 esp_err_to_name(error));
        return false;
    }
    wifi_provisioning_forget_server(server);
    s_http_server = NULL;
    return true;
}

static bool start_snapshot_server(uint16_t port)
{
    if (s_http_server != NULL) {
        ESP_LOGE(TAG,
                 "Snapshot HTTP server still exists after an earlier cleanup failure");
        return false;
    }
    httpd_config_t http_config = HTTPD_DEFAULT_CONFIG();
    http_config.server_port = port;
    /* Four camera-owned handlers plus five secure provisioning handlers. */
    http_config.max_uri_handlers = 9;
    /* With CONFIG_LWIP_MAX_SOCKETS=10, two RTSP sessions consume seven
     * descriptors and HTTPD consumes its listener/control pair. Bound HTTP to
     * one snapshot client so the configured maxima fit exactly. */
    http_config.max_open_sockets = 1;
    http_config.lru_purge_enable = true;
    if (httpd_start(&s_http_server, &http_config) != ESP_OK) return false;
    if (httpd_register_uri_handler(s_http_server, &s_snapshot_uri) != ESP_OK) {
        (void)stop_snapshot_server();
        return false;
    }
    if (httpd_register_uri_handler(s_http_server, &s_storage_uri) != ESP_OK) {
        (void)stop_snapshot_server();
        return false;
    }
    if (httpd_register_uri_handler(s_http_server,
            &s_provisioning_start_uri) != ESP_OK ||
            httpd_register_uri_handler(s_http_server,
            &s_ble_reboot_uri) != ESP_OK ||
            !wifi_provisioning_register_handlers(s_http_server, port)) {
        (void)stop_snapshot_server();
        return false;
    }
    return true;
}

static bool bind_udp_pair(rtsp_session_t *session, uint16_t *rtp_port,
                          uint16_t *rtcp_port)
{
    int last_error = 0;
    for (uint16_t port = UDP_PORT_FIRST; port + 1 <= UDP_PORT_LAST; port += 2) {
        int rtp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        int rtcp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (rtp >= 0) record_socket_open(1);
        if (rtcp >= 0) record_socket_open(1);
        if (rtp < 0 || rtcp < 0) {
            last_error = errno;
            close_tracked_socket(&rtp);
            close_tracked_socket(&rtcp);
            break;
        }
        struct sockaddr_in address = {
            .sin_family = AF_INET,
            .sin_addr.s_addr = htonl(INADDR_ANY),
            .sin_port = htons(port),
        };
        bool bound = bind(rtp, (struct sockaddr *)&address, sizeof(address)) == 0;
        if (!bound) last_error = errno;
        address.sin_port = htons((uint16_t)(port + 1));
        if (bound && bind(rtcp, (struct sockaddr *)&address,
                          sizeof(address)) != 0) {
            bound = false;
            last_error = errno;
        }
        if (bound) {
            struct timeval timeout = {.tv_sec = 0, .tv_usec = 200000};
            if (setsockopt(rtp, SOL_SOCKET, SO_SNDTIMEO, &timeout,
                           sizeof(timeout)) != 0) {
                last_error = errno;
                portENTER_CRITICAL(&s_stats_lock);
                ++s_stats.socket_option_failure_count;
                portEXIT_CRITICAL(&s_stats_lock);
                close_tracked_socket(&rtp);
                close_tracked_socket(&rtcp);
                break;
            }
            session->rtp_socket = rtp;
            session->rtcp_socket = rtcp;
            *rtp_port = port;
            *rtcp_port = (uint16_t)(port + 1);
            return true;
        }
        close_tracked_socket(&rtp);
        close_tracked_socket(&rtcp);
    }
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.udp_pair_failure_count;
    portEXIT_CRITICAL(&s_stats_lock);
    ESP_LOGE(TAG,
             "No bounded RTP/RTCP socket pair available in ports %u-%u: errno=%d",
             (unsigned)UDP_PORT_FIRST, (unsigned)UDP_PORT_LAST, last_error);
    return false;
}

static int poll_request(rtsp_session_t *session, const uint8_t **request,
                        size_t *request_length)
{
    for (size_t i = 0; i + 3 < session->request_used; ++i) {
        if (memcmp(session->request_buffer + i, "\r\n\r\n", 4) == 0) {
            *request = (const uint8_t *)session->request_buffer;
            *request_length = i + 4;
            return 1;
        }
    }
    if (session->request_used == sizeof(session->request_buffer)) return -2;
    int received = recv(session->control_socket,
            session->request_buffer + session->request_used,
            sizeof(session->request_buffer) - session->request_used, 0);
    if (received == 0) {
        session->peer_closed = true;
        return -1;
    }
    if (received < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
        session->last_control_errno = errno;
        return -1;
    }
    session->request_used += (size_t)received;
    for (size_t i = 0; i + 3 < session->request_used; ++i) {
        if (memcmp(session->request_buffer + i, "\r\n\r\n", 4) == 0) {
            *request = (const uint8_t *)session->request_buffer;
            *request_length = i + 4;
            return 1;
        }
    }
    return session->request_used == sizeof(session->request_buffer) ? -2 : 0;
}

static void consume_request(rtsp_session_t *session, size_t length)
{
    if (length > session->request_used) length = session->request_used;
    memmove(session->request_buffer, session->request_buffer + length,
            session->request_used - length);
    session->request_used -= length;
}

static bool udp_packet_sender(const uint8_t *packet, size_t length,
                              void *opaque)
{
    udp_sender_context_t *context = opaque;
    int sent = sendto(context->socket, packet, length, 0,
            (const struct sockaddr *)&context->destination,
            sizeof(context->destination));
    if (sent != (int)length) {
        context->last_errno = sent < 0 ? errno : EIO;
        return false;
    }
    ++context->packet_count;
    context->byte_count += (uint64_t)length;
    return true;
}

static bool stream_one_frame(rtsp_session_t *session)
{
    size_t jpeg_length = 0;
    uint8_t *jpeg = copy_camera_frame(&jpeg_length);
    if (jpeg == NULL) return false;
    udp_sender_context_t sender = {
        .socket = session->rtp_socket,
        .destination = session->rtp_destination,
    };
    uint64_t started_ms = monotonic_ms();
    bool result = rtp_jpeg_packetize(jpeg, jpeg_length,
            RTP_PACKET_BYTES, &session->rtp, udp_packet_sender, &sender);
    uint32_t elapsed_ms = (uint32_t)(monotonic_ms() - started_ms);
    free(jpeg);

    portENTER_CRITICAL(&s_stats_lock);
    s_stats.rtp_packet_count += sender.packet_count;
    s_stats.rtp_byte_count += sender.byte_count;
    s_stats.last_frame_bytes = (uint32_t)jpeg_length;
    s_stats.last_frame_send_ms = elapsed_ms;
    if (elapsed_ms > s_stats.max_frame_send_ms) {
        s_stats.max_frame_send_ms = elapsed_ms;
    }
    if (result) {
        ++s_stats.frame_transmit_count;
    } else {
        ++s_stats.frame_drop_count;
        if (sender.last_errno != 0) ++s_stats.rtp_send_failure_count;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    if (!result && sender.last_errno != 0) {
        ESP_LOGE(TAG, "RTP packet send failed: errno=%d", sender.last_errno);
    }
    return result;
}

static bool session_matches(const rtsp_session_t *session,
                            const rtsp_request_t *request)
{
    return request->has_session &&
            strcmp(request->session_id, session->session_id) == 0;
}

static bool get_server_ipv4(int socket_fd, char *output, size_t capacity)
{
    struct sockaddr_in local;
    socklen_t length = sizeof(local);
    if (getsockname(socket_fd, (struct sockaddr *)&local, &length) != 0)
        return false;
    return inet_ntoa_r(local.sin_addr, output, capacity) != NULL;
}

static bool handle_request(rtsp_session_t *session,
                           const rtsp_request_t *request, bool *close_session)
{
    *close_session = false;
    if (request->method == RTSP_METHOD_OPTIONS) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.options_count;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGI(TAG, "RTSP OPTIONS cseq=%u", (unsigned)request->cseq);
        return send_response(session->control_socket, request->cseq, 200, "OK",
                "Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN\r\n", NULL);
    }
    if (!request_is_authorized(request, &session->config)) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.auth_rejection_count;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGW(TAG, "RTSP authorization rejected method=%d cseq=%u",
                 (int)request->method, (unsigned)request->cseq);
        return send_response(session->control_socket, request->cseq, 401,
                "Unauthorized", "WWW-Authenticate: Bearer\r\n", NULL);
    }
    session->authenticated = true;

    if (request->method == RTSP_METHOD_DESCRIBE) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.describe_count;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGI(TAG, "RTSP DESCRIBE accepted cseq=%u",
                 (unsigned)request->cseq);
        char server_ip[INET_ADDRSTRLEN];
        char sdp[768];
        if (!get_server_ipv4(session->control_socket, server_ip,
                sizeof(server_ip)) || !rtsp_generate_sdp(sdp, sizeof(sdp),
                server_ip, session->config.node_id, session->config.room_id,
                session->rtp.ssrc, 10)) {
            return send_response(session->control_socket, request->cseq, 500,
                                 "Internal Server Error", NULL, NULL);
        }
        return send_response(session->control_socket, request->cseq, 200, "OK",
                "Content-Type: application/sdp\r\n", sdp);
    }

    if (request->method == RTSP_METHOD_SETUP) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.setup_count;
        portEXIT_CRITICAL(&s_stats_lock);
        if (!request->transport_supported) {
            return send_response(session->control_socket, request->cseq, 461,
                                 "Unsupported Transport", NULL, NULL);
        }
        if (session->state != SESSION_CONNECTED ||
                strstr(request->uri, "trackID=0") == NULL) {
            return send_response(session->control_socket, request->cseq, 455,
                                 "Method Not Valid in This State", NULL, NULL);
        }
        uint16_t server_rtp_port;
        uint16_t server_rtcp_port;
        if (!bind_udp_pair(session, &server_rtp_port, &server_rtcp_port)) {
            return send_response(session->control_socket, request->cseq, 453,
                                 "Not Enough Bandwidth", NULL, NULL);
        }
        session->rtp_destination = session->peer;
        session->rtp_destination.sin_port = htons(request->client_rtp_port);
        char headers[320];
        int length = snprintf(headers, sizeof(headers),
                "Transport: RTP/AVP;unicast;client_port=%u-%u;server_port=%u-%u;ssrc=%08X\r\n"
                "Session: %s;timeout=30\r\n",
                (unsigned)request->client_rtp_port,
                (unsigned)request->client_rtcp_port,
                (unsigned)server_rtp_port, (unsigned)server_rtcp_port,
                (unsigned)session->rtp.ssrc, session->session_id);
        if (length <= 0 || (size_t)length >= sizeof(headers)) return false;
        session->state = SESSION_SETUP;
        ESP_LOGI(TAG,
                 "RTSP SETUP accepted cseq=%u client_ports=%u-%u server_ports=%u-%u",
                 (unsigned)request->cseq,
                 (unsigned)request->client_rtp_port,
                 (unsigned)request->client_rtcp_port,
                 (unsigned)server_rtp_port, (unsigned)server_rtcp_port);
        return send_response(session->control_socket, request->cseq, 200, "OK",
                             headers, NULL);
    }

    if (request->method == RTSP_METHOD_PLAY) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.play_count;
        portEXIT_CRITICAL(&s_stats_lock);
        if (session->state != SESSION_SETUP || !session_matches(session, request)) {
            return send_response(session->control_socket, request->cseq, 454,
                                 "Session Not Found", NULL, NULL);
        }
        char headers[512];
        int length = snprintf(headers, sizeof(headers),
                "Session: %s;timeout=30\r\nRange: npt=0.000-\r\n"
                "RTP-Info: url=%s/trackID=0;seq=%u;rtptime=%u\r\n",
                session->session_id, request->uri,
                (unsigned)session->rtp.sequence,
                (unsigned)session->rtp.timestamp);
        if (length <= 0 || (size_t)length >= sizeof(headers) ||
                !send_response(session->control_socket, request->cseq, 200,
                               "OK", headers, NULL)) return false;
        session->state = SESSION_PLAYING;
        session->next_frame_ms = monotonic_ms();
        ESP_LOGI(TAG, "RTSP PLAY accepted cseq=%u",
                 (unsigned)request->cseq);
        return true;
    }

    if (request->method == RTSP_METHOD_TEARDOWN) {
        if (session->state == SESSION_CONNECTED || !session_matches(session, request)) {
            return send_response(session->control_socket, request->cseq, 454,
                                 "Session Not Found", NULL, NULL);
        }
        bool sent = send_response(session->control_socket, request->cseq, 200,
                "OK", NULL, NULL);
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.teardown_count;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGI(TAG, "RTSP TEARDOWN cseq=%u response_sent=%d",
                 (unsigned)request->cseq, sent);
        *close_session = true;
        return sent;
    }
    return send_response(session->control_socket, request->cseq, 501,
                         "Not Implemented", NULL, NULL);
}

static void release_client_slot(void)
{
    xSemaphoreTake(s_client_count_lock, portMAX_DELAY);
    if (s_client_count > 0) --s_client_count;
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.active_client_count = s_client_count;
    portEXIT_CRITICAL(&s_stats_lock);
    xSemaphoreGive(s_client_count_lock);
}

static void rtsp_client_task(void *opaque)
{
    rtsp_session_t *session = opaque;
    struct timeval receive_timeout = {
        .tv_sec = 0,
        .tv_usec = RTSP_RECEIVE_TIMEOUT_MS * 1000,
    };
    struct timeval send_timeout = {
        .tv_sec = RTSP_CONTROL_SEND_TIMEOUT_MS / 1000,
        .tv_usec = (RTSP_CONTROL_SEND_TIMEOUT_MS % 1000) * 1000,
    };
    int option_error = 0;
    if (setsockopt(session->control_socket, SOL_SOCKET, SO_RCVTIMEO,
                   &receive_timeout, sizeof(receive_timeout)) != 0) {
        option_error = errno;
    } else if (setsockopt(session->control_socket, SOL_SOCKET, SO_SNDTIMEO,
                          &send_timeout, sizeof(send_timeout)) != 0) {
        option_error = errno;
    }
    if (option_error != 0) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.socket_option_failure_count;
        ++s_stats.control_error_count;
        ++s_stats.client_connect_count;
        ++s_stats.client_disconnect_count;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGE(TAG,
                 "RTSP control socket timeout installation failed: errno=%d",
                 option_error);
        close_tracked_socket(&session->control_socket);
        free(session);
        release_client_slot();
        vTaskDelete(NULL);
        return;
    }
    int keepalive = 1;
    (void)setsockopt(session->control_socket, SOL_SOCKET, SO_KEEPALIVE,
                     &keepalive, sizeof(keepalive));
    session->last_activity_ms = monotonic_ms();
    char peer_ip[INET_ADDRSTRLEN] = {0};
    (void)inet_ntoa_r(session->peer.sin_addr, peer_ip, sizeof(peer_ip));
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.client_connect_count;
    portEXIT_CRITICAL(&s_stats_lock);
    ESP_LOGI(TAG, "RTSP client connected peer=%s:%u",
             peer_ip, (unsigned)ntohs(session->peer.sin_port));

    bool running = true;
    while (running) {
        uint64_t now = monotonic_ms();
        if (!wifi_manager_is_connected()) {
            ESP_LOGW(TAG, "RTSP session closed after Wi-Fi disconnect");
            portENTER_CRITICAL(&s_stats_lock);
            ++s_stats.wifi_disconnect_close_count;
            portEXIT_CRITICAL(&s_stats_lock);
            break;
        }
        if (session->state == SESSION_PLAYING && now >= session->next_frame_ms) {
            if (!stream_one_frame(session)) {
                ESP_LOGE(TAG, "RTP JPEG transmission failed; closing session");
                break;
            }
            session->next_frame_ms = now + RTSP_FRAME_INTERVAL_MS;
        }

        const uint8_t *request_data = NULL;
        size_t request_length = 0;
        int poll = poll_request(session, &request_data, &request_length);
        if (poll < 0) {
            if (poll == -2) {
                portENTER_CRITICAL(&s_stats_lock);
                ++s_stats.bad_request_count;
                portEXIT_CRITICAL(&s_stats_lock);
                (void)send_response(session->control_socket, 0, 400,
                                    "Bad Request", NULL, NULL);
            } else if (session->last_control_errno != 0) {
                portENTER_CRITICAL(&s_stats_lock);
                ++s_stats.control_error_count;
                portEXIT_CRITICAL(&s_stats_lock);
                ESP_LOGW(TAG, "RTSP control receive failed: errno=%d",
                         session->last_control_errno);
            } else if (session->peer_closed) {
                ESP_LOGI(TAG, "RTSP peer closed control connection");
            }
            break;
        }
        if (poll == 1) {
            rtsp_request_t request;
            bool close_session = false;
            if (!rtsp_parse_request(request_data, request_length, &request)) {
                portENTER_CRITICAL(&s_stats_lock);
                ++s_stats.bad_request_count;
                portEXIT_CRITICAL(&s_stats_lock);
                (void)send_response(session->control_socket, 0, 400,
                                    "Bad Request", NULL, NULL);
                break;
            }
            consume_request(session, request_length);
            if (!handle_request(session, &request, &close_session)) {
                portENTER_CRITICAL(&s_stats_lock);
                ++s_stats.control_error_count;
                portEXIT_CRITICAL(&s_stats_lock);
                break;
            }
            /* Public pre-authentication OPTIONS is discoverable but cannot be
             * used to retain one of the two client slots indefinitely. */
            if (session->authenticated) {
                session->last_activity_ms = monotonic_ms();
            }
            if (close_session) running = false;
        }
        if (running && rtsp_session_is_expired(monotonic_ms(),
                session->last_activity_ms, RTSP_SESSION_TIMEOUT_MS)) {
            ESP_LOGW(TAG, "Inactive RTSP client timed out");
            portENTER_CRITICAL(&s_stats_lock);
            ++s_stats.timeout_count;
            portEXIT_CRITICAL(&s_stats_lock);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    uint32_t stack_hwm = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.client_disconnect_count;
    if (stack_hwm < s_stats.minimum_client_stack_hwm_bytes) {
        s_stats.minimum_client_stack_hwm_bytes = stack_hwm;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    close_tracked_socket(&session->rtp_socket);
    close_tracked_socket(&session->rtcp_socket);
    close_tracked_socket(&session->control_socket);
    free(session);
    release_client_slot();
    vTaskDelete(NULL);
}

static bool reserve_client_slot(void)
{
    bool reserved = false;
    xSemaphoreTake(s_client_count_lock, portMAX_DELAY);
    if (s_client_count < RTSP_MAX_CLIENTS) {
        ++s_client_count;
        reserved = true;
        portENTER_CRITICAL(&s_stats_lock);
        s_stats.active_client_count = s_client_count;
        if (s_client_count > s_stats.max_active_client_count) {
            s_stats.max_active_client_count = s_client_count;
        }
        portEXIT_CRITICAL(&s_stats_lock);
    }
    xSemaphoreGive(s_client_count_lock);
    return reserved;
}

static int open_rtsp_listener(uint16_t port)
{
    int listen_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_socket < 0) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.listener_failure_count;
        s_stats.listener_bound = false;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGE(TAG, "RTSP socket creation failed: errno=%d", errno);
        return -1;
    }
    record_socket_open(1);
    int reuse = 1;
    (void)setsockopt(listen_socket, SOL_SOCKET, SO_REUSEADDR, &reuse,
                     sizeof(reuse));
    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_ANY),
        .sin_port = htons(port),
    };
    if (bind(listen_socket, (struct sockaddr *)&address, sizeof(address)) != 0 ||
            listen(listen_socket, RTSP_MAX_CLIENTS) != 0) {
        int socket_error = errno;
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.listener_failure_count;
        s_stats.listener_bound = false;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGE(TAG, "RTSP bind/listen failed on port %u: errno=%d",
                 (unsigned)port, socket_error);
        close_tracked_socket(&listen_socket);
        return -1;
    }
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.listener_bound = true;
    portEXIT_CRITICAL(&s_stats_lock);
    ESP_LOGI(TAG, "RTSP/RTP JPEG server listening on port %u", (unsigned)port);
    return listen_socket;
}

static void rtsp_listener_task(void *opaque)
{
    int listen_socket = (int)(intptr_t)opaque;
    uint16_t port = s_config.rtsp_port;
    uint32_t retry_delay_ms = LISTENER_RETRY_MIN_MS;
    while (true) {
        if (listen_socket < 0) {
            if (!wifi_manager_is_connected()) {
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }
            ESP_LOGW(TAG, "Retrying RTSP listener in %u ms",
                     (unsigned)retry_delay_ms);
            vTaskDelay(pdMS_TO_TICKS(retry_delay_ms));
            listen_socket = open_rtsp_listener(port);
            if (listen_socket < 0) {
                retry_delay_ms = retry_delay_ms >= LISTENER_RETRY_MAX_MS / 2U ?
                        LISTENER_RETRY_MAX_MS : retry_delay_ms * 2U;
                continue;
            }
            retry_delay_ms = LISTENER_RETRY_MIN_MS;
            portENTER_CRITICAL(&s_stats_lock);
            ++s_stats.listener_restart_count;
            portEXIT_CRITICAL(&s_stats_lock);
        }

        uint32_t listener_stack_hwm =
                (uint32_t)uxTaskGetStackHighWaterMark(NULL);
        portENTER_CRITICAL(&s_stats_lock);
        s_stats.listener_stack_hwm_bytes = listener_stack_hwm;
        portEXIT_CRITICAL(&s_stats_lock);
        struct sockaddr_in peer = {0};
        socklen_t peer_length = sizeof(peer);
        int client = accept(listen_socket, (struct sockaddr *)&peer,
                            &peer_length);
        if (client < 0) {
            if (errno == EINTR) continue;
            ESP_LOGE(TAG, "RTSP accept failed: errno=%d", errno);
            portENTER_CRITICAL(&s_stats_lock);
            ++s_stats.listener_failure_count;
            s_stats.listener_bound = false;
            portEXIT_CRITICAL(&s_stats_lock);
            close_tracked_socket(&listen_socket);
            continue;
        }
        record_socket_open(1);
        struct timeval send_timeout = {
            .tv_sec = RTSP_CONTROL_SEND_TIMEOUT_MS / 1000,
            .tv_usec = (RTSP_CONTROL_SEND_TIMEOUT_MS % 1000) * 1000,
        };
        if (setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &send_timeout,
                       sizeof(send_timeout)) != 0) {
            int option_error = errno;
            portENTER_CRITICAL(&s_stats_lock);
            ++s_stats.socket_option_failure_count;
            ++s_stats.control_error_count;
            portEXIT_CRITICAL(&s_stats_lock);
            ESP_LOGE(TAG,
                     "Accepted RTSP socket lacks bounded send timeout: errno=%d",
                     option_error);
            close_tracked_socket(&client);
            continue;
        }
        if (!reserve_client_slot()) {
            portENTER_CRITICAL(&s_stats_lock);
            ++s_stats.client_rejection_count;
            portEXIT_CRITICAL(&s_stats_lock);
            (void)send_response(client, 0, 453, "Not Enough Bandwidth", NULL,
                                NULL);
            close_tracked_socket(&client);
            continue;
        }
        rtsp_session_t *session = calloc(1, sizeof(*session));
        if (session == NULL) {
            close_tracked_socket(&client);
            release_client_slot();
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        session->control_socket = client;
        session->rtp_socket = -1;
        session->rtcp_socket = -1;
        session->peer = peer;
        session->config = s_config;
        session->state = SESSION_CONNECTED;
        session->rtp.sequence = (uint16_t)esp_random();
        session->rtp.timestamp = esp_random();
        session->rtp.timestamp_step = 9000;
        session->rtp.ssrc = esp_random();
        if (session->rtp.ssrc == 0) session->rtp.ssrc = 1;
        (void)snprintf(session->session_id, sizeof(session->session_id),
                       "%08X", (unsigned)esp_random());
        if (xTaskCreate(rtsp_client_task, "rtsp_client", RTSP_TASK_STACK_BYTES,
                session, 5, NULL) != pdPASS) {
            close_tracked_socket(&session->control_socket);
            free(session);
            release_client_slot();
        }
    }
}

bool camera_server_start(const app_config_t *config)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.start_attempt_count;
    bool already_started = s_stats.started;
    portEXIT_CRITICAL(&s_stats_lock);
    if (already_started) return true;
    if (config == NULL || !camera_capture_is_ready() ||
            !wifi_manager_is_connected()) {
        ESP_LOGW(TAG,
                 "Camera services not started: config=%d camera_ready=%d got_ip=%d",
                 config != NULL, camera_capture_is_ready(),
                 wifi_manager_is_connected());
        return false;
    }
    s_config = *config;
    if (s_client_count_lock == NULL) {
        s_client_count_lock = xSemaphoreCreateMutex();
        if (s_client_count_lock == NULL) return false;
    }
    resource_monitor_log_startup_snapshot("before_required_http_snapshot");
    if (!start_snapshot_server(config->snapshot_port)) {
        ESP_LOGE(TAG, "Snapshot HTTP server failed on port %u",
                 (unsigned)config->snapshot_port);
        resource_monitor_log_startup_snapshot("required_http_snapshot_failed");
        return false;
    }
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.snapshot_bound = true;
    portEXIT_CRITICAL(&s_stats_lock);
    resource_monitor_log_startup_snapshot("required_http_snapshot_ready");
    resource_monitor_log_startup_snapshot("before_required_rtsp_listener");
    int listen_socket = open_rtsp_listener(config->rtsp_port);
    if (listen_socket < 0) {
        bool snapshot_stopped = stop_snapshot_server();
        portENTER_CRITICAL(&s_stats_lock);
        s_stats.snapshot_bound = !snapshot_stopped;
        portEXIT_CRITICAL(&s_stats_lock);
        resource_monitor_log_startup_snapshot("required_rtsp_listener_failed");
        return false;
    }
    if (xTaskCreate(rtsp_listener_task, "rtsp_listener", 6144,
            (void *)(intptr_t)listen_socket, 5, NULL) != pdPASS) {
        close_tracked_socket(&listen_socket);
        bool snapshot_stopped = stop_snapshot_server();
        portENTER_CRITICAL(&s_stats_lock);
        s_stats.snapshot_bound = !snapshot_stopped;
        s_stats.listener_bound = false;
        portEXIT_CRITICAL(&s_stats_lock);
        resource_monitor_log_startup_snapshot("required_rtsp_task_failed");
        return false;
    }
    char ipv4[16] = {0};
    (void)wifi_manager_get_ipv4(ipv4, sizeof(ipv4));
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.start_success_count;
    s_stats.started = true;
    portEXIT_CRITICAL(&s_stats_lock);
    resource_monitor_log_startup_snapshot("required_rtsp_listener_ready");
    ESP_LOGI(TAG,
             "Camera services ready snapshot=http://%s:%u/api/snapshot rtsp=rtsp://%s:%u/camera node=%s room=%s authentication=required",
             ipv4, (unsigned)config->snapshot_port,
             ipv4, (unsigned)config->rtsp_port,
             config->node_id, config->room_id);
    return true;
}

bool camera_server_is_started(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    bool started = s_stats.started;
    portEXIT_CRITICAL(&s_stats_lock);
    return started;
}

void camera_server_get_stats(camera_server_stats_t *stats)
{
    if (stats == NULL) return;
    portENTER_CRITICAL(&s_stats_lock);
    *stats = s_stats;
    if (stats->minimum_client_stack_hwm_bytes == UINT32_MAX) {
        stats->minimum_client_stack_hwm_bytes = 0;
    }
    portEXIT_CRITICAL(&s_stats_lock);
}
