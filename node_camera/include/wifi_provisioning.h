#ifndef WIFI_PROVISIONING_H
#define WIFI_PROVISIONING_H

#include "esp_http_server.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    WIFI_PROVISIONING_REASON_NO_CREDENTIALS = 0,
    WIFI_PROVISIONING_REASON_RETRY_EXHAUSTED,
    WIFI_PROVISIONING_REASON_AUTHENTICATED_REQUEST,
} wifi_provisioning_reason_t;

typedef void (*wifi_provisioning_connected_callback_t)(void *context);

typedef struct {
    uint32_t ap_start_count;
    uint32_t ap_stop_count;
    uint32_t request_count;
    uint32_t request_error_count;
    uint32_t interface_rejection_count;
    uint32_t csrf_rejection_count;
    uint32_t scan_request_count;
    uint32_t scan_failure_count;
    uint32_t credential_submission_count;
    uint32_t credential_rejection_count;
    uint32_t credential_stage_failure_count;
    uint32_t candidate_connect_success_count;
    uint32_t candidate_connect_failure_count;
    bool initialized;
    bool active;
    bool worker_active;
    char state[16];
} wifi_provisioning_stats_t;

bool wifi_provisioning_init(wifi_provisioning_connected_callback_t callback,
                            void *context);
bool wifi_provisioning_activate(wifi_provisioning_reason_t reason);
bool wifi_provisioning_register_handlers(httpd_handle_t server,
                                         uint16_t server_port);
void wifi_provisioning_forget_server(httpd_handle_t server);
bool wifi_provisioning_get_ap_info(char *ssid, size_t ssid_capacity,
                                   char *ipv4, size_t ipv4_capacity,
                                   uint16_t *port);
void wifi_provisioning_get_stats(wifi_provisioning_stats_t *stats);

#endif /* WIFI_PROVISIONING_H */
