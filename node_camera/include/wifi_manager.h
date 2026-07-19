#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nvs_config.h"

#define WIFI_MANAGER_MAX_SCAN_RESULTS 16U

typedef enum {
    WIFI_CONNECTION_OUTCOME_TIMEOUT = 0,
    WIFI_CONNECTION_OUTCOME_CONNECTED,
    WIFI_CONNECTION_OUTCOME_EXHAUSTED,
} wifi_connection_outcome_t;

typedef struct {
    char ssid[WIFI_SSID_MAX_BYTES + 1U];
    int8_t rssi;
    uint8_t auth_mode;
} wifi_manager_scan_result_t;

typedef struct {
    uint32_t sta_start_event_count;
    uint32_t disconnect_event_count;
    uint32_t got_ip_event_count;
    uint32_t connect_attempt_count;
    uint32_t connect_call_failure_count;
    uint32_t retry_wakeup_count;
    uint32_t retry_attempt_count;
    uint32_t retry_timeout_count;
    uint32_t retry_exhausted_count;
    uint32_t current_connection_attempt;
    uint32_t connection_attempt_limit;
    uint32_t current_retry_delay_ms;
    uint32_t ap_start_event_count;
    uint32_t ap_stop_event_count;
    uint32_t ap_station_connect_count;
    uint32_t ap_station_disconnect_count;
    bool initialized;
    bool should_connect;
    bool connected;
    bool provisioning_ap_active;
    char ipv4[16];
    char ap_ipv4[16];
} wifi_manager_stats_t;

bool wifi_manager_init(void);
bool wifi_manager_connect(const char *ssid, const char *password);
bool wifi_manager_connect_bounded(const char *ssid, const char *password,
                                  uint32_t attempt_limit);
void wifi_manager_disconnect(void);
bool wifi_manager_is_connected(void);
bool wifi_manager_wait_for_connection(uint32_t timeout_ms);
wifi_connection_outcome_t wifi_manager_wait_for_connection_outcome(
        uint32_t timeout_ms);
bool wifi_manager_wait_for_retry_exhausted(uint32_t timeout_ms);
void wifi_manager_ack_retry_exhausted(void);
bool wifi_manager_get_ipv4(char *output, size_t capacity);
bool wifi_manager_start_provisioning_ap(const char *ssid, const char *password,
                                        char *ipv4, size_t ipv4_capacity);
bool wifi_manager_stop_provisioning_ap(void);
bool wifi_manager_get_ap_ipv4(char *output, size_t capacity);
bool wifi_manager_scan(wifi_manager_scan_result_t *results, uint16_t *count);
void wifi_manager_get_stats(wifi_manager_stats_t *stats);

#endif /* WIFI_MANAGER_H */
